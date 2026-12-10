#include "obd_client.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static uint32_t now_ms(const obd_client_t *client)
{
    return client->clock.now_ms(client->clock.context);
}

static void logf_line(const obd_client_t *client, const char *format, ...)
{
    char text[160];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);
    // Lo que viene del adaptador (nombre, errores) no debe partir la línea: en el puente
    // un salto de línea inyectaría un mensaje del protocolo USB. Se conservan los bytes
    // >= 0x80 (UTF-8 de los mensajes).
    for (char *c = text; *c != '\0'; ++c) {
        if ((unsigned char)*c < 0x20 || (unsigned char)*c == 0x7F) {
            *c = '?';
        }
    }
    client->io.log(client->io.context, text);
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

static void log_dtc_list(const obd_client_t *client, const char *label, const dtc_list_t *list)
{
    char codes[DTC_MONITOR_MAX_CODES * 6 + 16] = "";
    size_t pos = 0;
    switch (list->state) {
    case DTC_LIST_UNKNOWN:
        logf_line(client, "DTC %-17s sin respuesta", label);
        return;
    case DTC_LIST_UNSUPPORTED:
        logf_line(client, "DTC %-17s no soportado", label);
        return;
    case DTC_LIST_OK:
        break;
    }
    if (list->total == 0) {
        logf_line(client, "DTC %-17s ninguno", label);
        return;
    }
    for (size_t i = 0; i < list->count && pos < sizeof codes; ++i) {
        pos += (size_t)snprintf(codes + pos, sizeof codes - pos, "%s%s", i > 0 ? " " : "",
                                list->codes[i]);
    }
    if (list->total > list->count && pos < sizeof codes) {
        snprintf(codes + pos, sizeof codes - pos, " (+%u)",
                 (unsigned)(list->total - list->count));
    }
    logf_line(client, "DTC %-17s %s", label, codes);
}

bool obd_client_init(obd_client_t *client, const obd_client_config_t *config,
                     bool (*exchange)(void *context, const char *command, char *response,
                                      size_t capacity, uint32_t timeout_ms),
                     void *exchange_context, obd_clock_t clock, obd_client_io_t io,
                     const protocol_memory_t *memory)
{
    if (!client || !config || !exchange || !clock.now_ms || !clock.sleep_ms || !io.log ||
        !io.emit) {
        return false;
    }
    memset(client, 0, sizeof *client);
    client->config = *config;
    client->io = io;
    client->clock = clock;
    client->link.exchange = exchange;
    client->link.context = exchange_context;
    if (memory) {
        client->memory = *memory;
    } else {
        protocol_memory_init(&client->memory);
    }

    elm327_protocol_t learned = protocol_memory_preferred(&client->memory);
    if (learned != ELM327_PROTOCOL_UNKNOWN) {
        logf_line(client, "Protocolo aprendido: %s (se prueba primero)",
                  elm327_protocol_id(learned));
    }
    elm327_session_init(&client->session, &client->link, learned,
                        ELM327_SESSION_BACKOFF_BASE_MS, ELM327_SESSION_BACKOFF_MAX_MS);

    if (!obd_limiter_init(&client->limiter, elm327_transport(&client->link), clock, OBD_LIMITER_DEFAULT_MIN_INTERVAL_MS,
                          OBD_LIMITER_DEFAULT_MAX_PER_SECOND)) {
        return false;
    }
    client->transport = obd_limiter_transport(&client->limiter);
    dtc_monitor_init(&client->dtc, config->dtc_interval_ms, OBD_CLIENT_DTC_RETRY_MS);

    const power_config_t power_config = POWER_CONFIG_DEFAULT;
    if (!power_monitor_init(&client->power, &power_config)) {
        return false;
    }
    client->power_state = POWER_ACTIVE;
    return true;
}

static void log_adapter_name(obd_client_t *client)
{
    char raw[64];
    if (client->link.exchange(client->link.context, "ATI\r", raw, sizeof raw,
                              ELM327_TIMEOUT_AT_MS)) {
        char *name = raw + strspn(raw, "\r\n ");
        name[strcspn(name, "\r\n>")] = '\0';
        // Texto del adaptador: solo ASCII imprimible (sin controles C1 en UTF-8).
        for (char *c = name; *c != '\0'; ++c) {
            if ((unsigned char)*c < 0x20 || (unsigned char)*c > 0x7E) {
                *c = '?';
            }
        }
        logf_line(client, "Adaptador: %s", name);
    }
}

// Una línea por ECU y bloque de 32 PIDs, sin los que solo anuncian el bloque siguiente.
static void log_pids(const obd_client_t *client)
{
    for (size_t i = 0; i < client->pids.ecu_count; ++i) {
        const obd_ecu_pids_t *ecu = &client->pids.ecus[i];
        for (unsigned base = 0; base <= UINT8_MAX; base += 0x20) {
            char list[31 * 3 + 1] = "";
            size_t pos = 0;
            for (unsigned pid = base + 1; pid < base + 0x20; ++pid) {
                if (obd_pid_set_has(&ecu->pids, (uint8_t)pid)) {
                    pos += (size_t)snprintf(list + pos, sizeof list - pos, " %02X", pid);
                }
            }
            if (pos > 0) {
                logf_line(client, "PID soportados (ECU %lX):%s", (unsigned long)ecu->ecu, list);
            }
        }
    }
    if (!client->pids.complete) {
        logf_line(client, "PID soportados: lista incompleta");
    }
}

// Los PID que se turnan, una vez por conexión: todavía no salen en la telemetría (v3).
static void log_rotation(obd_client_t *client)
{
    if (client->logged_rotation || client->rotation.cycles == 0) {
        return;
    }
    client->logged_rotation = true;
    char list[120] = "";
    size_t pos = 0;
    for (unsigned i = 0; i < OBD_PARAM_COUNT; ++i) {
        if (!client->rotation.valid[i]) {
            continue;
        }
        char item[64];
        size_t length = (size_t)snprintf(item, sizeof item, " %s=%.5g", OBD_PARAMS[i].id,
                                         client->rotation.values[i]);
        if (length >= sizeof item) {
            length = sizeof item - 1;
        }
        if (pos + length >= sizeof list) {
            logf_line(client, "Parámetros:%s", list);
            pos = 0;
        }
        memcpy(list + pos, item, length + 1);
        pos += length;
    }
    if (pos > 0) {
        logf_line(client, "Parámetros:%s", list);
    }
}

// Al conectar, antes de la primera muestra. Devuelve false si el bus no responde: pedir la
// muestra sería otro intento igual de lento.
static bool discover_pids(obd_client_t *client)
{
    if (client->pids_settled) {
        return true;
    }
    obd_status_t status = obd_discover_pids(&client->transport, &client->pids);
    if (client->limiter.cancelled) {
        return false; // Ctrl+C, quizá a mitad de las máscaras
    }
    if (status == OBD_OK) {
        if (client->pids.complete) {
            client->pids_retried = false;
        } else if (elm327_session_lost(&client->session) && !client->pids_retried) {
            // Se cortó entre las máscaras: se reconecta para leerlas todas. Una sola vez, por
            // si ese bloque falla siempre.
            client->pids_retried = true;
            return false;
        }
        client->pids_settled = true;
        log_pids(client);
        return true;
    }
    return !elm327_session_lost(&client->session);
}

// Identificación, DTC y la línea de telemetría tras una muestra correcta. Devuelve true si
// salió la línea.
static bool publish_sample(obd_client_t *client, telemetry_sample_t *sample,
                           const power_input_t *input)
{
    client->logged_failures = 0;
    sample->has_battery_v = input->has_voltage;
    sample->battery_v = input->has_voltage ? input->voltage_v : 0.0;

    // Identificación tras la primera muestra (con ATSP0 el protocolo se detecta ahí).
    elm327_session_t *session = &client->session;
    if (elm327_session_identify(session, &client->transport)) {
        logf_line(client, "Primera respuesta en %u ms.",
                  (unsigned)(now_ms(client) - client->connected_at_ms));
        logf_line(client, "Protocolo: %s (%s)", elm327_protocol_id(session->protocol),
                  elm327_protocol_label(session->protocol));
        logf_line(client, "VIN:       %s", session->vin[0] ? session->vin : "no disponible");
        if (protocol_memory_remember(&client->memory, session->vin, session->protocol) &&
            client->io.save_protocols) {
            client->io.save_protocols(client->io.context, &client->memory);
        }
    }

    // DTC al iniciar y luego cada dtc_interval_ms, no en cada muestra.
    if (client->power.state == POWER_ACTIVE &&
        dtc_monitor_poll(&client->dtc, &client->transport, now_ms(client))) {
        log_dtc_list(client, "almacenados (03)", &client->dtc.stored);
        log_dtc_list(client, "pendientes (07)", &client->dtc.pending);
        log_dtc_list(client, "permanentes (0A)", &client->dtc.permanent);
    }

    log_rotation(client);

    // contracts/telemetry-v2.schema.json con el serializador del firmware.
    if (sample->partial) {
        if (!client->warned_partial) {
            logf_line(client, "Aviso: el vehículo no informa velocidad o temperatura; "
                              "sin telemetría v2.");
            client->warned_partial = true;
        }
        return false;
    }
    int written = telemetry_format_json_v2(sample, "obd2", NULL, client->dtc.stored.codes[0],
                                           client->dtc.stored.count, client->line,
                                           sizeof client->line);
    if (written > 0 && (size_t)written < sizeof client->line) {
        client->io.emit(client->io.context, client->line);
    }
    client->last_sample = *sample;
    ++client->sequence;
    return true;
}

// Muestra normal o sondeo OBD de reposo. Devuelve true si salió una línea de telemetría.
static bool sample_vehicle(obd_client_t *client, power_action_t action, uint32_t now)
{
    elm327_session_t *session = &client->session;
    power_input_t input = {0};
    unsigned failures_before = session->failures;
    bool was_connected = session->connected;

    if (!elm327_session_ensure(session, now)) {
        // Un intento fallido de conectar cuenta como silencio; la espera no. Tampoco hubo
        // voltaje: sin esto el monitor recordaría el último ATRV y, si el adaptador vuelve
        // ya en reposo, no consultaría las RPM (se quedaba dormido con el motor en marcha).
        input.obd_tried = session->failures != failures_before;
        input.voltage_tried = input.obd_tried;
        if (session->failures != client->logged_failures) {
            logf_line(client, "Adaptador sin respuesta; reintento en %u ms.",
                      (unsigned)elm327_session_backoff_ms(session));
            client->logged_failures = session->failures;
        }
        power_monitor_update(&client->power, input.obd_tried ? &input : NULL, now);
        return false;
    }
    if (!was_connected) {
        client->connected_at_ms = now_ms(client);
        memset(&client->pids, 0, sizeof client->pids); // podría ser otro vehículo
        client->pids_settled = false;
        memset(&client->rotation, 0, sizeof client->rotation);
        client->logged_rotation = false;
        client->warned_partial = false;
        log_adapter_name(client);
    }

    telemetry_sample_t sample;
    bool ok;
    if (action == POWER_ACTION_PROBE_OBD) {
        // Reposo sin voltaje: una sola solicitud (RPM), muy espaciada.
        uint8_t response[8];
        size_t length = 0;
        ok = obd_request_pid(&client->transport, 0x0C, response, sizeof response, &length) ==
                 OBD_OK &&
             obd_decode(0x0C, response, length, &sample.rpm);
    } else {
        ok = discover_pids(client) &&
             telemetry_collect_rotating(&client->transport, &client->pids, &client->rotation,
                                        client->sequence, &sample);
        if (ok && !client->pids_settled) {
            // Responde, pero no a las máscaras: se pide todo.
            client->pids_settled = true;
            logf_line(client, "PID soportados: desconocidos; se piden todos.");
        }
    }
    if (client->limiter.cancelled) {
        // Se pidió terminar (Ctrl+C): no es un fallo del vehículo. La muestra puede estar
        // completa si se cortó en el PID lento.
        return false;
    }
    // Un PID lento que calla no estropea la muestra, pero el enlace caído no se puede pasar por
    // alto. Tampoco si cayó en el ciclo anterior, al leer el voltaje o los DTC.
    ok = ok && !elm327_session_lost(session);
    elm327_session_report(session, ok, now_ms(client));
    input.obd_tried = true;
    input.obd_ok = ok;
    input.rpm = ok ? sample.rpm : 0.0;
    // ATRV en cada muestra, también si el OBD calla: es el indicio de apagado.
    input.voltage_tried = true;
    input.has_voltage = elm327_read_voltage(&client->link, &input.voltage_v);
    power_monitor_update(&client->power, &input, now_ms(client));

    if (!ok) {
        logf_line(client, "Aviso: falló la lectura OBD-II (%s)%s",
                  status_name(client->link.link_failed ? ELM327_ERR_LINK
                                                       : client->link.last_status),
                  session->connected ? "." : "; se reconectará.");
        return false;
    }
    if (action != POWER_ACTION_SAMPLE) {
        return false;
    }
    return publish_sample(client, &sample, &input);
}

uint32_t obd_client_step(obd_client_t *client, bool *emitted)
{
    if (emitted) {
        *emitted = false;
    }
    if (!client) {
        return OBD_CLIENT_IDLE_MS;
    }
    uint32_t start = now_ms(client);
    power_action_t action = power_monitor_next(&client->power, start);
    bool sent = false;

    if (action == POWER_ACTION_WAIT) {
        power_monitor_update(&client->power, NULL, start);
    } else if (action == POWER_ACTION_PROBE_VOLTAGE) {
        // Reposo: solo ATRV, que mide el adaptador sin tráfico en el bus.
        power_input_t input = {0};
        input.voltage_tried = true;
        input.has_voltage = elm327_read_voltage(&client->link, &input.voltage_v);
        power_monitor_update(&client->power, &input, start);
        if (client->config.verbose || client->power.state != POWER_SLEEP) {
            if (input.has_voltage) {
                logf_line(client, "Reposo: ATRV %.1f V", input.voltage_v);
            } else {
                logf_line(client, "Reposo: ATRV sin respuesta");
            }
        }
    } else {
        sent = sample_vehicle(client, action, start);
    }

    if (client->power.state != client->power_state) {
        logf_line(client, "Estado: %s -> %s", power_state_name(client->power_state),
                  power_state_name(client->power.state));
        if (client->power.state == POWER_SLEEP) {
            // Deja de consultar: al despertar se reinicia el adaptador y se identifica.
            elm327_session_suspend(&client->session);
            logf_line(client, "Reposo: sin consultas OBD; ATRV cada %u ms.",
                      (unsigned)client->power.config.voltage_probe_ms);
        }
        client->power_state = client->power.state;
    } else if (action == POWER_ACTION_PROBE_OBD && client->power.state == POWER_SLEEP) {
        // El sondeo conectó la sesión pero el motor sigue apagado: queda suspendida, para
        // reiniciar el adaptador al despertar como tras cualquier reposo.
        elm327_session_suspend(&client->session);
    }

    if (emitted) {
        *emitted = sent;
    }
    uint32_t period = sent || action == POWER_ACTION_SAMPLE ? client->config.sample_interval_ms
                                                            : OBD_CLIENT_IDLE_MS;
    uint32_t elapsed = now_ms(client) - start;
    return elapsed < period ? period - elapsed : 0;
}
