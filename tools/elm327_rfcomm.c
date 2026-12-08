#define _POSIX_C_SOURCE 200809L

#include "dtc_monitor.h"
#include "elm327.h"
#include "telemetry.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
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

// Intervalo mínimo P3min entre solicitudes OBD-II para KWP2000 (ver docs/seguridad.md).
enum {
    KWP_P3_MIN_MS = 60,
    DEFAULT_CHANNEL = 1,
    DEFAULT_SAMPLES = 10,
    DEFAULT_INTERVAL_MS = 1000,
    DEFAULT_TIMEOUT_MS = 10000,
    DEFAULT_DTC_INTERVAL_MS = 60000,
    DTC_RETRY_MS = 5000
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
    int fd;
    int timeout_ms;
    bool verbose;
    uint64_t last_exchange_end_ms;
} rfcomm_ctx_t;

static void drain_pending(int fd)
{
    char scratch[128];
    for (;;) {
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

static bool rfcomm_exchange(void *context, const char *command, char *response, size_t capacity)
{
    rfcomm_ctx_t *ctx = context;
    if (!ctx || ctx->fd < 0 || !command || !response || capacity < 2) {
        return false;
    }

    if (ctx->last_exchange_end_ms > 0) {
        uint64_t elapsed = monotonic_ms() - ctx->last_exchange_end_ms;
        if (elapsed < KWP_P3_MIN_MS) {
            sleep_ms(KWP_P3_MIN_MS - elapsed);
        }
    }
    if (g_stop) {
        return false;
    }

    drain_pending(ctx->fd);

    uint64_t start_ms = monotonic_ms();
    if (!write_all(ctx->fd, command, strlen(command))) {
        return false;
    }

    size_t total = 0;
    response[0] = '\0';
    uint64_t deadline = start_ms + (uint64_t)ctx->timeout_ms;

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
            return false;
        }
        if (ready == 0) {
            break;
        }
        if ((pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0 && (pfd.revents & POLLIN) == 0) {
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
            return false;
        }
        if (n == 0) {
            return false;
        }

        total += (size_t)n;
        response[total] = '\0';
        if (strchr(response, '>') != NULL) {
            ctx->last_exchange_end_ms = monotonic_ms();
            if (ctx->verbose) {
                fprintf(stderr, "[elm327 %4llu ms] TX: ",
                        (unsigned long long)(ctx->last_exchange_end_ms - start_ms));
                print_escaped(stderr, command);
                fputs(" | RX: ", stderr);
                print_escaped(stderr, response);
                fputc('\n', stderr);
            }
            return true;
        }
    }

    ctx->last_exchange_end_ms = monotonic_ms();
    if (ctx->verbose) {
        fprintf(stderr, "[elm327 TIMEOUT] TX: ");
        print_escaped(stderr, command);
        fputs(" | RX parcial: ", stderr);
        print_escaped(stderr, response);
        fputc('\n', stderr);
    }
    return false;
}

static void trim_at_reply(const char *raw, char *out, size_t out_size)
{
    if (!raw || !out || out_size == 0) {
        return;
    }
    size_t j = 0;
    for (const char *p = raw; *p != '\0' && j + 1 < out_size; ++p) {
        if (*p == '>' || *p == '\r' || *p == '\n') {
            if (j > 0 && out[j - 1] != ' ') {
                out[j++] = ' ';
            }
        } else {
            out[j++] = *p;
        }
    }
    while (j > 0 && out[j - 1] == ' ') {
        --j;
    }
    out[j] = '\0';
}

static bool parse_uint_arg(const char *arg, unsigned long *out)
{
    if (!arg || arg[0] == '\0') {
        return false;
    }
    char *end = NULL;
    errno = 0;
    unsigned long val = strtoul(arg, &end, 10);
    if (errno != 0 || end == arg || *end != '\0') {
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
            "  --timeout-ms <ms>     Timeout por comando AT/OBD (por defecto: %d)\n"
            "  --dtc-interval-ms <ms> Periodo de lectura de DTC 03/07/0A (por defecto: %d)\n"
            "  --verbose             Imprime intercambios TX/RX en stderr\n"
            "  --help                Muestra esta ayuda\n",
            prog, DEFAULT_CHANNEL, DEFAULT_SAMPLES, DEFAULT_INTERVAL_MS, DEFAULT_TIMEOUT_MS,
            DEFAULT_DTC_INTERVAL_MS);
}

static void log_dtc_list(const char *label, const dtc_list_t *list)
{
    fprintf(stderr, "DTC %-17s ", label);
    switch (list->state) {
    case DTC_LIST_UNKNOWN:
        fprintf(stderr, "sin respuesta\n");
        return;
    case DTC_LIST_UNSUPPORTED:
        fprintf(stderr, "no soportado\n");
        return;
    case DTC_LIST_OK:
        break;
    }
    if (list->total == 0) {
        fprintf(stderr, "ninguno\n");
        return;
    }
    for (size_t i = 0; i < list->count; ++i) {
        fprintf(stderr, "%s%s", i > 0 ? " " : "", list->codes[i]);
    }
    if (list->total > list->count) {
        fprintf(stderr, " (+%zu)", list->total - list->count);
    }
    fprintf(stderr, "\n");
}

int main(int argc, char **argv)
{
    const char *mac_str = NULL;
    unsigned long channel = DEFAULT_CHANNEL;
    unsigned long samples = DEFAULT_SAMPLES;
    unsigned long interval_ms = DEFAULT_INTERVAL_MS;
    unsigned long timeout_ms = DEFAULT_TIMEOUT_MS;
    unsigned long dtc_interval_ms = DEFAULT_DTC_INTERVAL_MS;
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
        } else if (strcmp(argv[i], "--timeout-ms") == 0 && i + 1 < argc) {
            if (!parse_uint_arg(argv[++i], &timeout_ms) || timeout_ms < 200) {
                fprintf(stderr, "Error: --timeout-ms debe ser >= 200.\n");
                return 2;
            }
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

    int fd = socket(AF_BLUETOOTH, SOCK_STREAM, BTPROTO_RFCOMM);
    if (fd < 0) {
        fprintf(stderr, "Error al abrir socket AF_BLUETOOTH: %s\n", strerror(errno));
        return 1;
    }

    struct rfcomm_sockaddr addr;
    memset(&addr, 0, sizeof addr);
    addr.rc_family = AF_BLUETOOTH;
    addr.rc_bdaddr = bdaddr;
    addr.rc_channel = (uint8_t)channel;

    fprintf(stderr, "Conectando a %s (RFCOMM canal %lu)...\n", mac_str, channel);
    if (connect(fd, (const struct sockaddr *)&addr, sizeof addr) != 0) {
        fprintf(stderr, "Error al conectar con %s: %s\n", mac_str, strerror(errno));
        close(fd);
        return 1;
    }

    rfcomm_ctx_t ctx = {
        .fd = fd,
        .timeout_ms = (int)timeout_ms,
        .verbose = verbose,
        .last_exchange_end_ms = 0,
    };
    elm327_link_t link = {rfcomm_exchange, &ctx};

    if (!elm327_initialize(&link)) {
        fprintf(stderr, "Error: elm327_initialize() falló.\n");
        close(fd);
        return 1;
    }

    char raw[128];
    char clean[128];
    if (rfcomm_exchange(&ctx, "ATI\r", raw, sizeof raw)) {
        trim_at_reply(raw, clean, sizeof clean);
        fprintf(stderr, "Adaptador: %s\n", clean);
    }
    if (rfcomm_exchange(&ctx, "ATRV\r", raw, sizeof raw)) {
        trim_at_reply(raw, clean, sizeof clean);
        fprintf(stderr, "Voltaje:   %s\n", clean);
    }

    const obd_transport_t transport = {elm327_request, &link};
    bool protocol_logged = false;
    unsigned seq = 0;
    dtc_monitor_t dtc_monitor;
    dtc_monitor_init(&dtc_monitor, (uint32_t)dtc_interval_ms, DTC_RETRY_MS);

    while (!g_stop && (samples == 0 || seq < samples)) {
        uint64_t cycle_start = monotonic_ms();
        telemetry_sample_t sample;

        if (!telemetry_collect(&transport, seq, &sample)) {
            if (g_stop) {
                break;
            }
            fprintf(stderr, "Aviso: falló la lectura OBD-II en secuencia %u.\n", seq);
            sleep_ms(interval_ms);
            continue;
        }

        // Identificación tras la primera respuesta: con ATSP0 el protocolo se detecta ahí.
        if (!protocol_logged) {
            elm327_protocol_t protocol;
            if (elm327_detect_protocol(&link, &protocol)) {
                fprintf(stderr, "Protocolo: %s (%s)\n", elm327_protocol_id(protocol),
                        elm327_protocol_label(protocol));
            } else {
                fprintf(stderr, "Protocolo: no detectado\n");
            }

            char vin[OBD_VIN_LENGTH + 1];
            obd_status_t vin_status = obd_read_vin(&transport, vin);
            if (vin_status == OBD_OK) {
                fprintf(stderr, "VIN:       %s\n", vin);
            } else if (vin_status == OBD_ERR_MALFORMED) {
                fprintf(stderr, "VIN:       respuesta inválida\n");
            } else {
                fprintf(stderr, "VIN:       no disponible\n");
            }
            protocol_logged = true;
        }

        // DTC al iniciar y luego cada --dtc-interval-ms, no en cada muestra.
        if (dtc_monitor_poll(&dtc_monitor, &transport, (uint32_t)monotonic_ms())) {
            log_dtc_list("almacenados (03)", &dtc_monitor.stored);
            log_dtc_list("pendientes (07)", &dtc_monitor.pending);
            log_dtc_list("permanentes (0A)", &dtc_monitor.permanent);
        }

        // contracts/telemetry-v2.schema.json con el serializador del firmware.
        char line[512];
        int written = telemetry_format_json_v2(&sample, "obd2", NULL, dtc_monitor.stored.codes[0],
                                               dtc_monitor.stored.count, line, sizeof line);
        if (written > 0 && (size_t)written < sizeof line) {
            puts(line);
            fflush(stdout);
        }

        ++seq;
        if (samples == 0 || seq < samples) {
            uint64_t elapsed = monotonic_ms() - cycle_start;
            if (elapsed < interval_ms) {
                sleep_ms(interval_ms - elapsed);
            }
        }
    }

    close(fd);
    return 0;
}
