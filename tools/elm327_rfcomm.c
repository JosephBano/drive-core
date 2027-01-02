#define _POSIX_C_SOURCE 200809L

#include "elm327_adapter.h"
#include "elm327_capture.h"
#include "elm327_reply.h"
#include "obd_client.h"
#include "protocol_memory.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef __linux__
#error "elm327_rfcomm requiere Linux (sockets AF_BLUETOOTH / RFCOMM)."
#endif

#ifndef AF_BLUETOOTH
#define AF_BLUETOOTH 31
#endif

#ifndef BTPROTO_RFCOMM
#define BTPROTO_RFCOMM 3
#endif

// ABI estable del kernel Linux para sockets RFCOMM (equivalente a <bluetooth/rfcomm.h>)
// sin requerir cabeceras ni librerías externas de libbluetooth.
typedef struct {
    uint8_t b[6];
} rfcomm_bdaddr_t;

struct rfcomm_sockaddr {
    sa_family_t rc_family;
    rfcomm_bdaddr_t rc_bdaddr;
    uint8_t rc_channel;
};

// La cadencia hacia el vehículo la impone obd_limiter (docs/seguridad.md).
enum {
    DEFAULT_CHANNEL = 1,
    DEFAULT_SAMPLES = 10,
    DEFAULT_INTERVAL_MS = 1000,
    DEFAULT_DTC_INTERVAL_MS = 60000
};

static volatile sig_atomic_t g_stop = 0;

static void handle_signal(int signo)
{
    (void)signo;
    g_stop = 1;
}

static uint64_t monotonic_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static void sleep_ms(uint64_t ms)
{
    struct timespec req;
    req.tv_sec = (time_t)(ms / 1000ULL);
    req.tv_nsec = (long)((ms % 1000ULL) * 1000000ULL);
    while (!g_stop && nanosleep(&req, &req) == -1 && errno == EINTR) {
    }
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    return -1;
}

// Convierte "AA:BB:CC:DD:EE:FF" a bdaddr_t (orden little-endian esperado por BlueZ).
static bool parse_mac(const char *str, rfcomm_bdaddr_t *out)
{
    if (!str || !out || strlen(str) != 17) {
        return false;
    }
    for (int i = 0; i < 6; ++i) {
        int hi = hex_nibble(str[i * 3]);
        int lo = hex_nibble(str[i * 3 + 1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        if (i < 5 && str[i * 3 + 2] != ':') {
            return false;
        }
        out->b[5 - i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

static void print_escaped(FILE *out, const char *text)
{
    for (const unsigned char *p = (const unsigned char *)text; *p != '\0'; ++p) {
        if (*p == '\r') {
            fputs("\\r", out);
        } else if (*p == '\n') {
            fputs("\\n", out);
        } else if (*p >= 0x20 && *p <= 0x7E) {
            fputc((int)*p, out);
        } else {
            fprintf(out, "\\x%02X", (unsigned)*p);
        }
    }
}

typedef struct {
    int fd; // -1 = sin conexión: el siguiente intercambio reconecta
    struct rfcomm_sockaddr addr;
    bool verbose;
} rfcomm_ctx_t;

// Abre la conexión RFCOMM. connect() puede tardar unos segundos si el adaptador no está.
static bool rfcomm_open(rfcomm_ctx_t *ctx)
{
    int fd = socket(AF_BLUETOOTH, SOCK_STREAM, BTPROTO_RFCOMM);
    if (fd < 0) {
        fprintf(stderr, "Error al abrir socket AF_BLUETOOTH: %s\n", strerror(errno));
        return false;
    }
    if (connect(fd, (const struct sockaddr *)&ctx->addr, sizeof ctx->addr) != 0) {
        fprintf(stderr, "Sin conexión Bluetooth con el adaptador: %s\n", strerror(errno));
        close(fd);
        return false;
    }
    ctx->fd = fd;
    fprintf(stderr, "Conectado por Bluetooth.\n");
    return true;
}

static void rfcomm_close(rfcomm_ctx_t *ctx)
{
    if (ctx->fd >= 0) {
        close(ctx->fd);
        ctx->fd = -1;
    }
}

static void drain_pending(int fd)
{
    char scratch[128];
    // Acotado: un adaptador que no para de enviar no bloquea el lazo.
    for (unsigned i = 0; i < 64; ++i) {
        ssize_t n = recv(fd, scratch, sizeof scratch, MSG_DONTWAIT);
        if (n <= 0) {
            break;
        }
    }
}

static bool write_all(int fd, const char *data, size_t len)
{
    size_t sent = 0;
    while (sent < len) {
        if (g_stop) {
            return false;
        }
        ssize_t n = write(fd, data + sent, len - sent);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (n == 0) {
            return false;
        }
        sent += (size_t)n;
    }
    return true;
}

static bool rfcomm_exchange(void *context, const char *command, char *response, size_t capacity,
                            uint32_t timeout_ms)
{
    rfcomm_ctx_t *ctx = context;
    if (!ctx || !command || !response || capacity < 2 || g_stop) {
        return false;
    }
    if (ctx->fd < 0 && !rfcomm_open(ctx)) {
        return false;
    }

    // Descarta lo pendiente sin transmitir nada (nunca un CR suelto).
    drain_pending(ctx->fd);

    uint64_t start_ms = monotonic_ms();
    if (!write_all(ctx->fd, command, strlen(command))) {
        rfcomm_close(ctx);
        return false;
    }

    size_t total = 0;
    size_t pending = 0;
    response[0] = '\0';
    uint64_t deadline = start_ms + timeout_ms;

    while (!g_stop) {
        uint64_t now = monotonic_ms();
        if (now >= deadline) {
            break;
        }
        int remaining = (int)(deadline - now);
        struct pollfd pfd;
        pfd.fd = ctx->fd;
        pfd.events = POLLIN;
        pfd.revents = 0;

        int ready = poll(&pfd, 1, remaining);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            rfcomm_close(ctx); // el siguiente intercambio reconecta
            return false;
        }
        if (ready == 0) {
            break;
        }
        if ((pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0 && (pfd.revents & POLLIN) == 0) {
            rfcomm_close(ctx);
            return false;
        }

        size_t space = capacity - 1 - total;
        if (space == 0) {
            return false;
        }

        ssize_t n = read(ctx->fd, response + total, space);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            // Adaptador apagado o fuera de alcance (ECONNRESET, EIO...): reconectar.
            rfcomm_close(ctx);
            return false;
        }
        if (n == 0) {
            rfcomm_close(ctx);
            return false;
        }

        // Algunos clones envían NUL antes del prompt: se descartan para que strchr vea el '>'.
        size_t kept = total;
        for (size_t i = total; i < total + (size_t)n; ++i) {
            if (response[i] != '\0') {
                response[kept++] = response[i];
            }
        }
        total = kept;
        response[total] = '\0';
        if (strchr(response, '>') != NULL) {
            if (ctx->verbose) {
                fprintf(stderr, "[elm327 %4llu ms] TX: ",
                        (unsigned long long)(monotonic_ms() - start_ms));
                print_escaped(stderr, command);
                fputs(" | RX: ", stderr);
                print_escaped(stderr, response);
                fputc('\n', stderr);
            }
            return true;
        }
        // El vehículo pidió tiempo: el adaptador sigue esperando y aquí también.
        const size_t now_pending = elm327_reply_pending(response);
        if (now_pending > pending && pending < ELM327_PENDING_MAX) {
            pending = now_pending;
            const uint64_t extended = monotonic_ms() + ELM327_PENDING_EXTRA_MS;
            deadline = extended > deadline ? extended : deadline;
        }
    }

    if (ctx->verbose) {
        fprintf(stderr, "[elm327 TIMEOUT %u ms] TX: ", (unsigned)timeout_ms);
        print_escaped(stderr, command);
        fputs(" | RX parcial: ", stderr);
        print_escaped(stderr, response);
        fputc('\n', stderr);
    }
    return false;
}

static bool parse_uint_arg(const char *arg, unsigned long *out)
{
    if (!arg || arg[0] == '\0') {
        return false;
    }
    if (!isdigit((unsigned char)arg[0])) {
        return false; // strtoul aceptaría "-1" como un número enorme
    }
    char *end = NULL;
    errno = 0;
    unsigned long val = strtoul(arg, &end, 10);
    if (errno != 0 || end == arg || *end != '\0' || val > UINT32_MAX) {
        return false;
    }
    *out = val;
    return true;
}

static void print_usage(const char *prog)
{
    fprintf(stderr,
            "Uso: %s --mac <AA:BB:CC:DD:EE:FF> [opciones]\n"
            "Opciones:\n"
            "  --mac <MAC>           Dirección Bluetooth del adaptador ELM327 (obligatoria)\n"
            "  --channel <1..30>     Canal RFCOMM (por defecto: %d)\n"
            "  --samples <N>         Número de muestras (0 = continuo hasta Ctrl+C; por defecto: %d)\n"
            "  --interval-ms <ms>    Periodo mínimo entre muestras (por defecto: %d)\n"
            "  --dtc-interval-ms <ms> Periodo de lectura de DTC 03/07/0A (por defecto: %d)\n"
            "  --protocol-file <ruta> Recuerda el protocolo por vehículo (VIN) entre ejecuciones\n"
            "                        (contiene el VIN: dato personal)\n"
            "  --capture <ruta>      Guarda cada intercambio en un archivo JSONL nuevo\n"
            "                        (contiene el VIN: dato personal)\n"
            "  --verbose             Imprime intercambios TX/RX en stderr\n"
            "  --help                Muestra esta ayuda\n",
            prog, DEFAULT_CHANNEL, DEFAULT_SAMPLES, DEFAULT_INTERVAL_MS, DEFAULT_DTC_INTERVAL_MS);
}

static uint32_t clock_now(void *context)
{
    (void)context;
    return (uint32_t)monotonic_ms();
}

static bool clock_sleep(void *context, uint32_t ms)
{
    (void)context;
    sleep_ms(ms);
    return !g_stop; // Ctrl+C: el limitador no consulta al vehículo
}

// Crea el archivo de captura, solo legible por el usuario. No reutiliza uno que exista: se
// mezclarían dos sesiones.
static FILE *open_capture(const char *path)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    FILE *file = fd >= 0 ? fdopen(fd, "w") : NULL;
    if (!file) {
        fprintf(stderr, "Error: no se pudo crear la captura %s: %s\n", path, strerror(errno));
        if (fd >= 0) {
            close(fd);
        }
    }
    return file;
}

typedef struct {
    elm327_capture_t exchange;
    FILE *file;
} capture_ctx_t;

static void capture_line(void *context, const char *line, size_t length)
{
    capture_ctx_t *capture = context;
    if (fwrite(line, 1, length, capture->file) != length || fflush(capture->file) != 0) {
        fprintf(stderr, "Aviso: falló la escritura de la captura; se desactiva.\n");
        fclose(capture->file);
        capture->file = NULL;
        capture->exchange.enabled = false;
    }
}

static void load_protocol_memory(const char *path, protocol_memory_t *memory)
{
    protocol_memory_init(memory);
    FILE *file = path ? fopen(path, "r") : NULL;
    if (!file) {
        return;
    }
    char text[512];
    size_t n = fread(text, 1, sizeof text - 1, file);
    text[n] = '\0';
    fclose(file);
    protocol_memory_parse(memory, text);
}

static void log_line(void *context, const char *text)
{
    (void)context;
    fprintf(stderr, "%s\n", text);
}

static void emit_line(void *context, const char *json)
{
    (void)context;
    puts(json);
    fflush(stdout);
}

static void save_protocol_memory(void *context, const protocol_memory_t *memory)
{
    const char *path = context;
    char text[512];
    int written = protocol_memory_format(memory, text, sizeof text);
    // Contiene el VIN: solo legible por el usuario.
    // open() con 0600 no cambia un archivo que ya existía: fchmod lo corrige.
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0 && fchmod(fd, 0600) != 0) {
        close(fd);
        fd = -1;
    }
    FILE *file = fd >= 0 ? fdopen(fd, "w") : NULL;
    if (fd >= 0 && !file) {
        close(fd);
    }
    if (!file || written < 0 || (size_t)written >= sizeof text || fputs(text, file) == EOF) {
        fprintf(stderr, "Aviso: no se pudo guardar %s\n", path);
    } else {
        fprintf(stderr, "Protocolo guardado en %s\n", path);
    }
    if (file) {
        fclose(file);
    }
}

int main(int argc, char **argv)
{
    const char *mac_str = NULL;
    unsigned long channel = DEFAULT_CHANNEL;
    unsigned long samples = DEFAULT_SAMPLES;
    unsigned long interval_ms = DEFAULT_INTERVAL_MS;
    unsigned long dtc_interval_ms = DEFAULT_DTC_INTERVAL_MS;
    const char *protocol_file = NULL;
    const char *capture_file = NULL;
    bool verbose = false;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            print_usage(argv[0]);
            return 0;
        } else if (strcmp(argv[i], "--mac") == 0 && i + 1 < argc) {
            mac_str = argv[++i];
        } else if (strcmp(argv[i], "--channel") == 0 && i + 1 < argc) {
            if (!parse_uint_arg(argv[++i], &channel) || channel < 1 || channel > 30) {
                fprintf(stderr, "Error: --channel debe estar entre 1 y 30.\n");
                return 2;
            }
        } else if (strcmp(argv[i], "--samples") == 0 && i + 1 < argc) {
            if (!parse_uint_arg(argv[++i], &samples)) {
                fprintf(stderr, "Error: --samples inválido.\n");
                return 2;
            }
        } else if (strcmp(argv[i], "--interval-ms") == 0 && i + 1 < argc) {
            if (!parse_uint_arg(argv[++i], &interval_ms)) {
                fprintf(stderr, "Error: --interval-ms inválido.\n");
                return 2;
            }
        } else if (strcmp(argv[i], "--protocol-file") == 0 && i + 1 < argc) {
            protocol_file = argv[++i];
        } else if (strcmp(argv[i], "--capture") == 0 && i + 1 < argc) {
            capture_file = argv[++i];
        } else if (strcmp(argv[i], "--dtc-interval-ms") == 0 && i + 1 < argc) {
            if (!parse_uint_arg(argv[++i], &dtc_interval_ms) || dtc_interval_ms < 1000) {
                fprintf(stderr, "Error: --dtc-interval-ms debe ser >= 1000.\n");
                return 2;
            }
        } else if (strcmp(argv[i], "--verbose") == 0) {
            verbose = true;
        } else if (argv[i][0] != '-' && !mac_str) {
            mac_str = argv[i];
        } else {
            fprintf(stderr, "Error: argumento desconocido '%s'.\n", argv[i]);
            print_usage(argv[0]);
            return 2;
        }
    }

    rfcomm_bdaddr_t bdaddr;
    if (!mac_str || !parse_mac(mac_str, &bdaddr)) {
        fprintf(stderr, "Error: indica una dirección MAC válida (--mac AA:BB:CC:DD:EE:FF).\n");
        print_usage(argv[0]);
        return 2;
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = handle_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    static capture_ctx_t capture;
    if (capture_file) {
        capture.file = open_capture(capture_file);
        if (!capture.file) {
            return 2;
        }
    }

    rfcomm_ctx_t ctx = {.fd = -1, .verbose = verbose};
    ctx.addr.rc_family = AF_BLUETOOTH;
    ctx.addr.rc_bdaddr = bdaddr;
    ctx.addr.rc_channel = (uint8_t)channel;
    fprintf(stderr, "Adaptador %s (RFCOMM canal %lu)\n", mac_str, channel);

    // Mismo cliente que el firmware: sesión con reconexión, limitador, política y reposo.
    protocol_memory_t memory;
    load_protocol_memory(protocol_file, &memory);
    static obd_client_t client;
    static elm327_adapter_t elm;
    const obd_client_config_t config = {(uint32_t)interval_ms, (uint32_t)dtc_interval_ms,
                                        verbose};
    const obd_clock_t clock = {clock_now, clock_sleep, NULL};
    const obd_client_io_t io = {log_line, emit_line,
                                protocol_file ? save_protocol_memory : NULL,
                                (void *)protocol_file};
    const elm327_capture_io_t capture_io = {rfcomm_exchange, &ctx,         clock_now,
                                            NULL,            capture_line, &capture};
    elm327_capture_init(&capture.exchange, &capture_io);
    vehicle_adapter_t adapter =
        elm327_adapter_init(&elm, elm327_capture_exchange, &capture.exchange);
    if (!obd_client_init(&client, &config, adapter, clock, io, &memory)) {
        fprintf(stderr, "Error: configuración inválida.\n");
        return 2;
    }

    while (!g_stop && (samples == 0 || client.sequence < samples)) {
        // En reposo solo hay ATRV cada 10 s: no se captura.
        capture.exchange.enabled = capture.file && client.power.state != POWER_SLEEP;
        uint32_t wait = obd_client_step(&client, NULL);
        if (samples == 0 || client.sequence < samples) {
            sleep_ms(wait);
        }
    }

    rfcomm_close(&ctx);
    if (capture.file && fclose(capture.file) != 0) {
        fprintf(stderr, "Aviso: la captura pudo quedar incompleta.\n");
    }
    return 0;
}

