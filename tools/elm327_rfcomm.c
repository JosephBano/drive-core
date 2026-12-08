#define _POSIX_C_SOURCE 200809L

#include "dtc_monitor.h"
#include "elm327.h"
#include "elm327_session.h"
#include "obd_limiter.h"
#include "power_monitor.h"
#include "protocol_memory.h"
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

// La cadencia hacia el vehículo la impone obd_limiter (docs/seguridad.md).
enum {
    DEFAULT_CHANNEL = 1,
    DEFAULT_SAMPLES = 10,
    DEFAULT_INTERVAL_MS = 1000,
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

        total += (size_t)n;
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
            "  --dtc-interval-ms <ms> Periodo de lectura de DTC 03/07/0A (por defecto: %d)\n"
            "  --protocol-file <ruta> Recuerda el protocolo por vehículo (VIN) entre ejecuciones\n"
            "                        (contiene el VIN: dato personal)\n"
            "  --verbose             Imprime intercambios TX/RX en stderr\n"
            "  --help                Muestra esta ayuda\n",
            prog, DEFAULT_CHANNEL, DEFAULT_SAMPLES, DEFAULT_INTERVAL_MS, DEFAULT_DTC_INTERVAL_MS);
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

static const char *status_name(elm327_status_t status)
{
    switch (status) {
    case ELM327_OK: return "OK";
    case ELM327_ERR_EMPTY: return "respuesta vacía";
    case ELM327_ERR_NO_DATA: return "NO DATA";
    case ELM327_ERR_STOPPED: return "STOPPED";
    case ELM327_ERR_UNABLE_TO_CONNECT: return "UNABLE TO CONNECT";
    case ELM327_ERR_BUS_ERROR: return "error de bus";
    case ELM327_ERR_UNKNOWN_CMD: return "comando desconocido";
    case ELM327_ERR_FORMAT: return "formato inválido";
    case ELM327_ERR_OVERFLOW: return "respuesta demasiado larga";
    case ELM327_ERR_LINK: return "el adaptador no responde";
    }
    return "?";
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

static void save_protocol_memory(const char *path, const protocol_memory_t *memory)
{
    char text[512];
    int written = protocol_memory_format(memory, text, sizeof text);
    FILE *file = fopen(path, "w");
    if (!file || written < 0 || (size_t)written >= sizeof text || fputs(text, file) == EOF) {
        fprintf(stderr, "Aviso: no se pudo guardar %s\n", path);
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

    rfcomm_ctx_t ctx = {.fd = -1, .verbose = verbose};
    ctx.addr.rc_family = AF_BLUETOOTH;
    ctx.addr.rc_bdaddr = bdaddr;
    ctx.addr.rc_channel = (uint8_t)channel;
    fprintf(stderr, "Adaptador %s (RFCOMM canal %lu)\n", mac_str, channel);

    // Mismo camino que el firmware: sesión con reconexión, limitador y política.
    elm327_link_t link = ELM327_LINK(rfcomm_exchange, &ctx);
    protocol_memory_t memory;
    load_protocol_memory(protocol_file, &memory);
    elm327_protocol_t learned = protocol_memory_preferred(&memory);
    if (learned != ELM327_PROTOCOL_UNKNOWN) {
        fprintf(stderr, "Protocolo aprendido: %s (se prueba primero)\n",
                elm327_protocol_id(learned));
    }
    elm327_session_t session;
    elm327_session_init(&session, &link, learned, ELM327_SESSION_BACKOFF_BASE_MS,
                        ELM327_SESSION_BACKOFF_MAX_MS);

    obd_limiter_t limiter;
    const obd_transport_t elm = {elm327_request, &link};
    const obd_clock_t clock = {clock_now, clock_sleep, NULL};
    obd_limiter_init(&limiter, elm, clock, OBD_LIMITER_DEFAULT_MIN_INTERVAL_MS,
                     OBD_LIMITER_DEFAULT_MAX_PER_SECOND);
    const obd_transport_t transport = obd_limiter_transport(&limiter);

    dtc_monitor_t dtc_monitor;
    dtc_monitor_init(&dtc_monitor, (uint32_t)dtc_interval_ms, DTC_RETRY_MS);
    unsigned seq = 0;
    unsigned logged_failures = 0;
    uint64_t connected_at = 0;
    power_monitor_t power;
    const power_config_t power_config = POWER_CONFIG_DEFAULT;
    power_monitor_init(&power, &power_config);
    power_state_t power_state = POWER_ACTIVE;

    while (!g_stop && (samples == 0 || seq < samples)) {
        uint64_t cycle_start = monotonic_ms();
        uint32_t now = (uint32_t)cycle_start;
        power_action_t action = power_monitor_next(&power, now);
        power_input_t input = {0};
        bool emitted = false;

        if (action == POWER_ACTION_WAIT) {
            power_monitor_update(&power, NULL, now);
        } else if (action == POWER_ACTION_PROBE_VOLTAGE) {
            // Reposo: solo ATRV, que mide el adaptador sin tráfico en el bus.
            input.voltage_tried = true;
            input.has_voltage = elm327_read_voltage(&link, &input.voltage_v);
            power_monitor_update(&power, &input, now);
            if (verbose || power.state != POWER_SLEEP) {
                fprintf(stderr, "Reposo: ATRV %s\n", input.has_voltage ? "leído" : "sin respuesta");
            }
        } else {
            unsigned failures_before = session.failures;
            bool was_connected = session.connected;
            if (!elm327_session_ensure(&session, now)) {
                // Un intento fallido de conectar cuenta como silencio; la espera no.
                if (session.failures != failures_before) {
                    input.obd_tried = true;
                }
                if (session.failures != logged_failures) {
                    fprintf(stderr, "Adaptador sin respuesta; reintento en %u ms.\n",
                            (unsigned)elm327_session_backoff_ms(&session));
                    logged_failures = session.failures;
                }
                power_monitor_update(&power, input.obd_tried ? &input : NULL, now);
            } else {
                if (!was_connected) {
                    connected_at = monotonic_ms();
                    char raw[64];
                    if (rfcomm_exchange(&ctx, "ATI\r", raw, sizeof raw, ELM327_TIMEOUT_AT_MS)) {
                        char *name = raw + strspn(raw, "\r\n ");
                        name[strcspn(name, "\r>")] = '\0';
                        fprintf(stderr, "Adaptador: %s\n", name);
                    }
                }

                telemetry_sample_t sample;
                bool ok;
                if (action == POWER_ACTION_PROBE_OBD) {
                    // Reposo sin voltaje: una sola solicitud (RPM), muy espaciada.
                    uint8_t response[8];
                    size_t length = 0;
                    ok = obd_request_pid(&transport, 0x0C, response, sizeof response, &length) ==
                             OBD_OK &&
                         obd_decode(0x0C, response, length, &sample.rpm);
                } else {
                    ok = telemetry_collect(&transport, seq, &sample);
                }
                elm327_session_report(&session, ok, (uint32_t)monotonic_ms());
                input.obd_tried = true;
                input.obd_ok = ok;
                input.rpm = ok ? sample.rpm : 0.0;
                // ATRV en cada muestra, también si el OBD calla: es el indicio de apagado.
                input.voltage_tried = true;
                input.has_voltage = elm327_read_voltage(&link, &input.voltage_v);
                power_monitor_update(&power, &input, (uint32_t)monotonic_ms());

                if (!ok) {
                    if (g_stop) {
                        break;
                    }
                    fprintf(stderr, "Aviso: falló la lectura OBD-II (%s)%s\n",
                            status_name(link.last_status),
                            session.connected ? "." : "; se reconectará.");
                } else if (action == POWER_ACTION_SAMPLE) {
                    logged_failures = 0;
                    sample.has_battery_v = input.has_voltage;
                    sample.battery_v = input.has_voltage ? input.voltage_v : 0.0;

                    // Identificación tras la primera muestra (con ATSP0 el protocolo se
                    // detecta ahí).
                    if (elm327_session_identify(&session, &transport)) {
                        fprintf(stderr, "Primera respuesta en %llu ms.\n",
                                (unsigned long long)(monotonic_ms() - connected_at));
                        fprintf(stderr, "Protocolo: %s (%s)\n",
                                elm327_protocol_id(session.protocol),
                                elm327_protocol_label(session.protocol));
                        fprintf(stderr, "VIN:       %s\n",
                                session.vin[0] ? session.vin : "no disponible");
                        if (protocol_file &&
                            protocol_memory_remember(&memory, session.vin, session.protocol)) {
                            save_protocol_memory(protocol_file, &memory);
                            fprintf(stderr, "Protocolo guardado en %s\n", protocol_file);
                        }
                    }

                    // DTC al iniciar y luego cada --dtc-interval-ms, no en cada muestra.
                    if (power.state == POWER_ACTIVE &&
                        dtc_monitor_poll(&dtc_monitor, &transport, (uint32_t)monotonic_ms())) {
                        log_dtc_list("almacenados (03)", &dtc_monitor.stored);
                        log_dtc_list("pendientes (07)", &dtc_monitor.pending);
                        log_dtc_list("permanentes (0A)", &dtc_monitor.permanent);
                    }

                    // contracts/telemetry-v2.schema.json con el serializador del firmware.
                    char line[512];
                    int written = telemetry_format_json_v2(
                        &sample, "obd2", NULL, dtc_monitor.stored.codes[0],
                        dtc_monitor.stored.count, line, sizeof line);
                    if (written > 0 && (size_t)written < sizeof line) {
                        puts(line);
                        fflush(stdout);
                    }
                    ++seq;
                    emitted = true;
                }
            }
        }

        if (power.state != power_state) {
            fprintf(stderr, "Estado: %s -> %s\n", power_state_name(power_state),
                    power_state_name(power.state));
            if (power.state == POWER_SLEEP) {
                // Deja de consultar: al despertar se reinicia el adaptador y se identifica.
                elm327_session_suspend(&session);
                fprintf(stderr, "Reposo: sin consultas OBD; ATRV cada %u ms.\n",
                        (unsigned)power_config.voltage_probe_ms);
            }
            power_state = power.state;
        }

        if (samples == 0 || seq < samples) {
            uint64_t elapsed = monotonic_ms() - cycle_start;
            uint64_t period = emitted || action == POWER_ACTION_SAMPLE ? interval_ms : 200;
            if (elapsed < period) {
                sleep_ms(period - elapsed);
            }
        }
    }

    rfcomm_close(&ctx);
    return 0;
}

