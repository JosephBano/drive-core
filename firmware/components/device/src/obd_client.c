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
                     vehicle_adapter_t adapter, obd_clock_t clock, obd_client_io_t io,
                     const protocol_memory_t *memory)
{
    if (!client || !config || !adapter.ensure || !adapter.suspend || !adapter.transport.request ||
        !clock.now_ms || !clock.sleep_ms || !io.log || !io.emit) {
        return false;
    }
    memset(client, 0, sizeof *client);
    client->config = *config;
    client->io = io;
    client->clock = clock;
    client->adapter = adapter;
    if (memory) {
        client->memory = *memory;
    } else {
        protocol_memory_init(&client->memory);
    }

    obd_protocol_t learned = protocol_memory_preferred(&client->memory);
    if (learned != OBD_PROTOCOL_UNKNOWN) {
        logf_line(client, "Protocolo aprendido: %s (se prueba primero)",
                  obd_protocol_id(learned));
    }

    if (!obd_limiter_init(&client->limiter, adapter.transport, clock,
                          OBD_LIMITER_DEFAULT_MIN_INTERVAL_MS,
                          OBD_LIMITER_DEFAULT_MAX_PER_SECOND)) {
        return false;
    }
    client->transport = obd_limiter_transport(&client->limiter);
    client->uds_transport = obd_j1979_2_transport(&client->j1979_2, client->transport);
    dtc_monitor_init(&client->dtc, config->dtc_interval_ms, OBD_CLIENT_DTC_RETRY_MS);

    power_config_t power_config = POWER_CONFIG_DEFAULT;
    if (!adapter.read_voltage) {
        power_config.voltage_probe_ms = 0;
    }
    if (!power_monitor_init(&client->power, &power_config)) {
        return false;
    }
    client->power_state = POWER_ACTIVE;
    return true;
}

bool obd_client_enable_v3(obd_client_t *client, const obd_client_v3_t *config)
{
    if (!client || !config || !client->clock.now_ms || client->v3 || client->sequence ||
        !config->emit || !config->buffer || config->size < TELEMETRY_V3_JSON_MAX) {
        return false;
    }
    const telemetry_session_t session = {
        .trip_id = "t", .device_id = config->device_id, .firmware = config->firmware,
    };
    if (telemetry_format_session_json(&session, NULL, 0) < 0) {
        return false;
    }
    client->v3 = config;
    client->uptime_clock = now_ms(client);
    client->uptime_ms = client->uptime_clock;
    return true;
}

void obd_client_set_gnss(obd_client_t *client, bool (*read)(void *context, gnss_fix_t *fix),
                         void *context)
{
    client->read_gnss = read;
    client->gnss_context = context;
}

bool obd_client_trip_id(const obd_client_t *client, char id[TELEMETRY_TRIP_ID_MAX + 1])
{
    if (!client || !client->v3 || !id) {
        return false;
    }
    if (client->trip_id[0] != '\0') {
        strcpy(id, client->trip_id);
    } else {
        telemetry_format_trip_id(id, client->v3->boot_id, client->trip_number);
    }
    return true;
}

static void log_adapter_name(obd_client_t *client)
{
    const vehicle_adapter_t *adapter = &client->adapter;
    char name[64] = {0};
    if (adapter->name && adapter->name(adapter->context, name, sizeof name)) {
        name[sizeof name - 1] = '\0';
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

// Los PID que se turnan, una vez por conexión.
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

static void clear_connection(obd_client_t *client)
{
    client->connected = false;
    client->identified = false;
    memset(&client->identity, 0, sizeof client->identity);
}

static void suspend_adapter(obd_client_t *client)
{
    client->adapter.suspend(client->adapter.context);
    clear_connection(client);
}

static bool adapter_lost(const obd_client_t *client)
{
    const vehicle_adapter_t *adapter = &client->adapter;
    return adapter->lost && adapter->lost(adapter->context);
}

static void read_voltage(const vehicle_adapter_t *adapter, power_input_t *input)
{
    if (adapter->read_voltage) {
        input->voltage_tried = true;
        input->has_voltage = adapter->read_voltage(adapter->context, &input->voltage_v);
    }
}

static const obd_transport_t *vehicle_transport(const obd_client_t *client)
{
    return client->uses_uds ? &client->uds_transport : &client->transport;
}

// Lee las máscaras con el servicio 01 y, si el vehículo contesta pero no las da, como DID de
// J1979-2. Recuerda cuál respondió.
static obd_status_t discover_source(obd_client_t *client)
{
    obd_status_t status = obd_discover_pids(&client->transport, &client->pids);
    bool uses_uds = false;
    if ((status == OBD_ERR_NO_RESPONSE || status == OBD_ERR_NEGATIVE) &&
        !client->limiter.cancelled && !adapter_lost(client)) {
        status = obd_discover_pids(&client->uds_transport, &client->pids);
        uses_uds = true;
    }
    if (status == OBD_OK) {
        client->uses_uds = uses_uds;
    }
    return status;
}

// Al conectar, antes de la primera muestra. Devuelve false si el bus no responde: pedir la
// muestra sería otro intento igual de lento.
static bool discover_pids(obd_client_t *client)
{
    if (client->pids_settled) {
        return true;
    }
    const obd_status_t status = discover_source(client);
    if (client->limiter.cancelled) {
        return false; // Ctrl+C, quizá a mitad de las máscaras
    }
    if (status == OBD_OK) {
        if (client->pids.complete) {
            client->pids_retried = false;
        } else if (adapter_lost(client) && !client->pids_retried) {
            // Se cortó entre las máscaras: se reconecta para leerlas todas. Una sola vez, por
            // si ese bloque falla siempre.
            client->pids_retried = true;
            return false;
        }
        client->pids_settled = true;
        if (client->uses_uds) {
            logf_line(client, "Fuente: SAE J1979-2 (OBD sobre UDS).");
        }
        log_pids(client);
        return true;
    }
    return !adapter_lost(client);
}

static bool start_trip(obd_client_t *client)
{
    const obd_client_v3_t *v3 = client->v3;
    char trip_id[sizeof client->trip_id];
    telemetry_format_trip_id(trip_id, v3->boot_id, client->trip_number);
    const telemetry_session_t session = {
        .trip_id = trip_id,
        .device_id = v3->device_id,
        .firmware = v3->firmware,
        .vin = client->identity.vin,
        .protocol = client->identity.protocol,
        .supported_pids = client->pids.known ? &client->pids.all : NULL,
        .j1979_2 = client->uses_uds,
    };
    const int written = telemetry_format_session_json(&session, v3->buffer, v3->size);
    if (written < 0 || (size_t)written >= v3->size) {
        logf_line(client, "No se pudo serializar session-v1.");
        return false;
    }
    strcpy(client->trip_id, trip_id);
    ++client->trip_number;
    v3->emit(client->io.context, client->trip_id, true, v3->buffer);
    return true;
}

static bool emit_v3_sample(obd_client_t *client, const telemetry_sample_t *sample,
                           const telemetry_values_t *values)
{
    const obd_client_v3_t *v3 = client->v3;
    const uint64_t uptime = client->uptime_ms + (uint32_t)(now_ms(client) - client->uptime_clock);
    const bool first = client->trip_id[0] == '\0';
    const char *source = client->adapter.simulated ? "sim" : client->uses_uds ? "j1979-2" : "j1979";
    int written = telemetry_format_json_v3(sample, values, source, uptime,
                                          &client->last_fix, &client->dtc,
                                          first ? NULL : v3->buffer, first ? 0 : v3->size);
    if (written < 0 || (size_t)written >= v3->size) {
        logf_line(client, "No se pudo serializar telemetry-v3.");
        return false;
    }
    if (first) {
        if (!start_trip(client)) {
            return false;
        }
        telemetry_format_json_v3(sample, values, source, uptime,
                                 &client->last_fix, &client->dtc, v3->buffer, v3->size);
    }
    v3->emit(client->io.context, client->trip_id, false, v3->buffer);
    return true;
}

// Identificación, DTC y la línea de telemetría tras recibir lecturas.
static bool publish_sample(obd_client_t *client, telemetry_sample_t *sample,
                           const power_input_t *input, const telemetry_values_t *values)
{
    sample->has_battery_v = input->has_voltage;
    sample->battery_v = input->has_voltage ? input->voltage_v : 0.0;

    const vehicle_adapter_t *adapter = &client->adapter;
    vehicle_identity_t identity = {0};
    if (!client->identified && adapter->identify &&
        adapter->identify(adapter->context, vehicle_transport(client), &identity)) {
        identity.vin[OBD_VIN_LENGTH] = '\0';
        client->identified = true;
        client->identity = identity;
        const char *protocol = obd_protocol_id(identity.protocol);
        logf_line(client, "Primera respuesta en %u ms.",
                  (unsigned)(now_ms(client) - client->connected_at_ms));
        logf_line(client, "Protocolo: %s (%s)", protocol ? protocol : "no disponible",
                  obd_protocol_label(identity.protocol));
        logf_line(client, "VIN:       %s", identity.vin[0] ? identity.vin : "no disponible");
        if (protocol_memory_remember(&client->memory, identity.vin, identity.protocol) &&
            client->io.save_protocols) {
            client->io.save_protocols(client->io.context, &client->memory);
        }
    }

    // DTC al iniciar y luego cada dtc_interval_ms, no en cada muestra.
    if (client->power.state == POWER_ACTIVE &&
        dtc_monitor_poll(&client->dtc, vehicle_transport(client), now_ms(client))) {
        log_dtc_list(client, "almacenados (03)", &client->dtc.stored);
        log_dtc_list(client, "pendientes (07)", &client->dtc.pending);
        log_dtc_list(client, "permanentes (0A)", &client->dtc.permanent);
    }

    log_rotation(client);

    if (!client->v3 && sample->partial) {
        if (!client->warned_partial) {
            logf_line(client, "Aviso: el vehículo no informa velocidad o temperatura; "
                              "sin telemetría v2.");
            client->warned_partial = true;
        }
        return false;
    }
    if (adapter->simulated) {
        client->last_fix = gnss_simulate_fix(sample->sequence);
    } else if (client->read_gnss) {
        gnss_fix_t fix;
        const bool has_fix = client->read_gnss(client->gnss_context, &fix);
        client->last_fix = has_fix ? fix : (gnss_fix_t){0}; // nunca se repite la anterior
    }
    if (client->v3) {
        if (!emit_v3_sample(client, sample, values)) {
            return false;
        }
    } else {
        const char *source = adapter->simulated ? "simulated" : "obd2";
        const int written = telemetry_format_json_v2(sample, source, &client->last_fix,
                                                     client->dtc.stored.codes[0], client->dtc.stored.count,
                                                     client->line, sizeof client->line);
        if (written <= 0 || (size_t)written >= sizeof client->line) {
            return false;
        }
        client->io.emit(client->io.context, client->line);
    }
    client->last_sample = *sample;
    ++client->sequence;
    return true;
}

// Muestra normal o sondeo OBD de reposo. Devuelve true si salió una línea de telemetría.
static bool sample_vehicle(obd_client_t *client, power_action_t action, uint32_t now)
{
    const vehicle_adapter_t *adapter = &client->adapter;
    power_input_t input = {0};
    uint32_t retry_ms = 0;
    vehicle_connection_t connection = adapter->ensure(
        adapter->context, now, protocol_memory_preferred(&client->memory), &retry_ms);
    if (connection == VEHICLE_WAIT) {
        clear_connection(client);
        power_monitor_update(&client->power, NULL, now);
        return false;
    }
    if (connection == VEHICLE_UNAVAILABLE) {
        clear_connection(client);
        // Un intento fallido cuenta como silencio y, si se puede medir voltaje, invalida
        // la última lectura. Así se sondean las RPM cuando el adaptador vuelve en reposo.
        input.obd_tried = true;
        input.voltage_tried = adapter->read_voltage != NULL;
        logf_line(client, "Adaptador sin respuesta; reintento en %u ms.", (unsigned)retry_ms);
        power_monitor_update(&client->power, &input, now);
        return false;
    }
    client->connected = true;
    if (connection == VEHICLE_CONNECTED) {
        client->identified = false;
        memset(&client->identity, 0, sizeof client->identity);
        client->connected_at_ms = now_ms(client);
        memset(&client->pids, 0, sizeof client->pids); // podría ser otro vehículo
        client->pids_settled = false;
        memset(&client->rotation, 0, sizeof client->rotation);
        client->logged_rotation = false;
        client->warned_partial = false;
        log_adapter_name(client);
    }

    telemetry_sample_t sample;
    telemetry_values_t values;
    telemetry_values_t *fresh = client->v3 && action == POWER_ACTION_SAMPLE ? &values : NULL;
    bool ok;
    if (action == POWER_ACTION_PROBE_OBD) {
        // Reposo sin voltaje: una sola solicitud (RPM), muy espaciada.
        uint8_t response[8];
        size_t length = 0;
        ok = obd_request_pid(vehicle_transport(client), 0x0C, response, sizeof response, &length) ==
                 OBD_OK &&
             obd_decode(0x0C, response, length, &sample.rpm);
    } else {
        // Sin máscaras, a ciegas solo se pide con el servicio 01.
        ok = discover_pids(client);
        const obd_transport_t *transport =
            client->pids.known ? vehicle_transport(client) : &client->transport;
        ok = ok && telemetry_collect_cycle(transport, &client->pids, &client->rotation,
                                           client->sequence, &sample, fresh);
        if (ok && !client->pids_settled) {
            // Responde, pero no a las máscaras: se pide todo.
            client->pids_settled = true;
            client->uses_uds = false;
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
    bool lost = adapter_lost(client);
    ok = ok && !lost;
    bool connected;
    if (adapter->report_sample) {
        connected = adapter->report_sample(adapter->context, ok, now_ms(client));
    } else if (lost) {
        adapter->suspend(adapter->context);
        connected = false;
    } else {
        connected = true;
    }
    if (!connected) {
        clear_connection(client);
    }
    input.obd_tried = true;
    input.obd_ok = ok && (!fresh || fresh->present[OBD_PARAM_ENGINE_RPM]);
    input.rpm = input.obd_ok ? sample.rpm : 0.0;
    if (ok && fresh && fresh->present[OBD_PARAM_VEHICLE_SPEED]) {
        input.has_speed = true;
        input.speed_kmh = sample.speed_kmh;
    }
    // El voltaje ayuda a detectar el apagado, aunque el OBD no responda.
    read_voltage(adapter, &input);
    power_monitor_update(&client->power, &input, now_ms(client));

    if (!ok) {
        const char *error = adapter->error ? adapter->error(adapter->context) : NULL;
        logf_line(client, "Aviso: falló la lectura OBD-II (%s)%s",
                  error ? error : "sin muestra", connected ? "." : "; se reconectará.");
        return false;
    }
    if (action != POWER_ACTION_SAMPLE) {
        return false;
    }
    return publish_sample(client, &sample, &input, fresh);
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
    if (client->v3) {
        client->uptime_ms += (uint32_t)(start - client->uptime_clock);
        client->uptime_clock = start;
    }
    power_action_t action = power_monitor_next(&client->power, start);
    bool sent = false;

    if (action == POWER_ACTION_WAIT) {
        power_monitor_update(&client->power, NULL, start);
    } else if (action == POWER_ACTION_PROBE_VOLTAGE) {
        // Reposo: el voltaje se mide sin tráfico en el bus.
        power_input_t input = {0};
        read_voltage(&client->adapter, &input);
        power_monitor_update(&client->power, &input, start);
        if (client->config.verbose || client->power.state != POWER_SLEEP) {
            if (input.has_voltage) {
                logf_line(client, "Reposo: voltaje %.1f V", input.voltage_v);
            } else {
                logf_line(client, "Reposo: voltaje sin respuesta");
            }
        }
    } else {
        sent = sample_vehicle(client, action, start);
    }

    if (client->power.state != client->power_state) {
        logf_line(client, "Estado: %s -> %s", power_state_name(client->power_state),
                  power_state_name(client->power.state));
        if (client->power.state == POWER_SLEEP) {
            suspend_adapter(client);
            if (client->v3) {
                client->trip_id[0] = '\0';
                client->sequence = 0;
                dtc_monitor_init(&client->dtc, client->config.dtc_interval_ms,
                                 OBD_CLIENT_DTC_RETRY_MS);
            }
            if (client->adapter.read_voltage) {
                logf_line(client, "Reposo: sondeo de voltaje cada %u ms.",
                          (unsigned)client->power.config.voltage_probe_ms);
            } else {
                logf_line(client, "Reposo: sondeo de RPM cada %u ms.",
                          (unsigned)client->power.config.obd_probe_ms);
            }
        }
        client->power_state = client->power.state;
    } else if (action == POWER_ACTION_PROBE_OBD && client->power.state == POWER_SLEEP) {
        // El sondeo conectó la sesión pero el motor sigue apagado: queda suspendida, para
        // reiniciar el adaptador al despertar como tras cualquier reposo.
        suspend_adapter(client);
    }

    if (emitted) {
        *emitted = sent;
    }
    uint32_t period = sent || action == POWER_ACTION_SAMPLE ? client->config.sample_interval_ms
                                                            : OBD_CLIENT_IDLE_MS;
    uint32_t elapsed = now_ms(client) - start;
    return elapsed < period ? period - elapsed : 0;
}
