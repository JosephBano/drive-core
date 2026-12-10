#include "telemetry.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

enum { MODE_CURRENT_DATA = 0x01, COOLANT = 0x05, RPM = 0x0C, SPEED = 0x0D };

static bool read_pid(const obd_transport_t *transport, uint8_t pid, double *value)
{
    uint8_t response[4];
    size_t length;
    return obd_request_pid(transport, pid, response, sizeof response, &length) == OBD_OK &&
           obd_decode(pid, response, length, value);
}

static bool in_catalog(uint8_t pid)
{
    for (unsigned i = 0; i < OBD_PARAM_COUNT; ++i) {
        if (OBD_PARAMS[i].service == MODE_CURRENT_DATA && OBD_PARAMS[i].pid == pid) {
            return true;
        }
    }
    return false;
}

// El siguiente PID lento que soporta el vehículo, o 0 si no hay. Solo con la lista conocida:
// preguntar a ciegas costaría un NO DATA por cada uno.
static uint8_t next_slow_pid(telemetry_rotation_t *rotation, const obd_pids_t *pids)
{
    if (!rotation || !pids || !pids->known) {
        return 0;
    }
    for (unsigned i = 0; i <= UINT8_MAX; ++i) {
        const unsigned position = rotation->next + i;
        const uint8_t pid = (uint8_t)position;
        if (pid != COOLANT && pid != RPM && pid != SPEED && in_catalog(pid) &&
            obd_pid_set_has(&pids->all, pid)) {
            if (position > UINT8_MAX) {
                ++rotation->cycles;
            }
            rotation->next = pid + 1u;
            return pid;
        }
    }
    return 0;
}

static bool read_slow_pid(const obd_transport_t *transport, uint8_t pid,
                          telemetry_rotation_t *rotation, telemetry_values_t *values)
{
    uint8_t response[6]; // eco y hasta 4 bytes de datos
    size_t length;
    const bool ok =
        obd_request_pid(transport, pid, response, sizeof response, &length) == OBD_OK;
    bool read = false;
    for (unsigned i = 0; i < OBD_PARAM_COUNT; ++i) {
        if (OBD_PARAMS[i].service == MODE_CURRENT_DATA && OBD_PARAMS[i].pid == pid) {
            rotation->valid[i] = ok && obd_decode_param((obd_param_t)i, response, length,
                                                        &rotation->values[i]);
            if (values && rotation->valid[i]) {
                values->present[i] = true;
                values->values[i] = rotation->values[i];
                read = true;
            }
        }
    }
    return read;
}

bool telemetry_collect_cycle(const obd_transport_t *transport, const obd_pids_t *pids,
                             telemetry_rotation_t *rotation, unsigned sequence,
                             telemetry_sample_t *sample, telemetry_values_t *values)
{
    if (!transport || !transport->request || !sample) {
        return false;
    }

    if (values) {
        *values = (telemetry_values_t){0};
    }
    double rpm = 0.0;
    double speed = 0.0;
    double coolant = 0.0;
    const bool has_speed = obd_pid_supported(pids, SPEED);
    const bool has_coolant = obd_pid_supported(pids, COOLANT);

    // Las RPM se piden siempre: de ellas depende el reposo.
    const bool rpm_read = read_pid(transport, RPM, &rpm);
    if (!rpm_read && !values) {
        return false;
    }
    const bool speed_read = has_speed && read_pid(transport, SPEED, &speed);
    if (has_speed && !speed_read && !values) {
        return false;
    }

    const bool coolant_due =
        has_coolant && (!rotation || rotation->turn % TELEMETRY_COOLANT_EVERY == 0);
    const uint8_t slow = coolant_due ? 0 : next_slow_pid(rotation, pids);
    bool slow_read = false;
    bool coolant_read = false;
    if (slow != 0) {
        slow_read = read_slow_pid(transport, slow, rotation, values);
        coolant = rotation->values[OBD_PARAM_ENGINE_COOLANT_TEMP];
    } else if (has_coolant) {
        coolant_read = read_pid(transport, COOLANT, &coolant);
        if (!coolant_read && !values) {
            return false;
        }
        if (rotation) {
            if (coolant_read) {
                rotation->values[OBD_PARAM_ENGINE_COOLANT_TEMP] = coolant;
            } else {
                coolant = rotation->values[OBD_PARAM_ENGINE_COOLANT_TEMP];
            }
        }
    }
    if (rotation) {
        ++rotation->turn;
    }

    if (values) {
        values->present[OBD_PARAM_ENGINE_RPM] = rpm_read;
        values->values[OBD_PARAM_ENGINE_RPM] = rpm;
        values->present[OBD_PARAM_VEHICLE_SPEED] = speed_read;
        values->values[OBD_PARAM_VEHICLE_SPEED] = speed;
        values->present[OBD_PARAM_ENGINE_COOLANT_TEMP] = coolant_read;
        values->values[OBD_PARAM_ENGINE_COOLANT_TEMP] = coolant;
        if (!rpm_read && !speed_read && !coolant_read && !slow_read) {
            return false;
        }
    }

    sample->sequence = sequence;
    sample->rpm = rpm;
    sample->speed_kmh = speed;
    sample->coolant_c = coolant;
    sample->has_battery_v = false;
    sample->battery_v = 0.0;
    sample->partial = !rpm_read || !speed_read || !has_coolant || (slow == 0 && !coolant_read);
    return true;
}

bool telemetry_collect_rotating(const obd_transport_t *transport, const obd_pids_t *pids,
                                telemetry_rotation_t *rotation, unsigned sequence,
                                telemetry_sample_t *sample)
{
    return telemetry_collect_cycle(transport, pids, rotation, sequence, sample, NULL);
}

bool telemetry_collect(const obd_transport_t *transport, const obd_pids_t *pids,
                       unsigned sequence, telemetry_sample_t *sample)
{
    return telemetry_collect_rotating(transport, pids, NULL, sequence, sample);
}

bool telemetry_collect_simulated(unsigned step, telemetry_sample_t *sample)
{
    const obd_transport_t transport = {.request = obd_simulated_request, .context = &step};
    return telemetry_collect(&transport, NULL, step, sample);
}

int telemetry_format_json(const telemetry_sample_t *sample, char *buffer, size_t size)
{
    if (!sample || sample->partial || !buffer || size == 0) {
        return -1;
    }

    return snprintf(buffer, size,
                    "{\"version\":1,\"source\":\"simulated\",\"sequence\":%u,"
                    "\"rpm\":%.2f,\"speed_kmh\":%.0f,\"coolant_c\":%.0f}",
                    sample->sequence, sample->rpm, sample->speed_kmh, sample->coolant_c);
}

// Añade texto como snprintf y acumula la longitud total aunque no quepa.
static void append(char *buffer, size_t size, size_t *pos, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    char *dest = buffer && *pos < size ? buffer + *pos : NULL;
    int written = vsnprintf(dest, dest ? size - *pos : 0, format, args);
    va_end(args);
    if (written > 0) {
        *pos += (size_t)written;
    }
}

int telemetry_format_json_v2(const telemetry_sample_t *sample, const char *source,
                             const gnss_fix_t *gnss, const char *dtcs, size_t dtc_count,
                             char *buffer, size_t size)
{
    if (!sample || sample->partial || !source || (strcmp(source, "simulated") != 0 && strcmp(source, "obd2") != 0) ||
        (dtc_count > 0 && !dtcs) || (!buffer && size > 0) ||
        (sample->has_battery_v && !(sample->battery_v >= 0.0 && sample->battery_v <= 40.0))) {
        return -1;
    }

    size_t pos = 0;
    append(buffer, size, &pos,
           "{\"version\":2,\"source\":\"%s\",\"sequence\":%u,"
           "\"rpm\":%.2f,\"speed_kmh\":%.0f,\"coolant_c\":%.0f,",
           source, sample->sequence, sample->rpm, sample->speed_kmh, sample->coolant_c);
    if (sample->has_battery_v) {
        append(buffer, size, &pos, "\"battery_v\":%.1f,", sample->battery_v);
    }
    append(buffer, size, &pos, "\"gnss\":");
    if (gnss && gnss->valid) {
        append(buffer, size, &pos,
               "{\"valid\":true,\"lat\":%.6f,\"lon\":%.6f,\"speed_kmh\":%.1f}",
               gnss->latitude, gnss->longitude, gnss->speed_kmh);
    } else {
        append(buffer, size, &pos, "{\"valid\":false}");
    }
    append(buffer, size, &pos, ",\"dtcs\":[");
    for (size_t i = 0; i < dtc_count; ++i) {
        append(buffer, size, &pos, "%s\"%.5s\"", i > 0 ? "," : "", dtcs + 6 * i);
    }
    append(buffer, size, &pos, "]}");
    return (int)pos;
}

bool telemetry_format_simulated(unsigned step, char *buffer, size_t size)
{
    telemetry_sample_t sample;
    if (!telemetry_collect_simulated(step, &sample)) {
        return false;
    }

    int written = telemetry_format_json(&sample, buffer, size);
    return written >= 0 && (size_t)written < size;
}

bool telemetry_simulate_v2(unsigned step, uint32_t now_ms, dtc_monitor_t *monitor,
                           telemetry_sample_t *sample, gnss_fix_t *fix, char *buffer,
                           size_t size)
{
    if (!monitor || !buffer || size == 0) {
        return false;
    }

    const obd_transport_t transport = {.request = obd_simulated_request, .context = &step};
    telemetry_sample_t collected;
    if (!telemetry_collect(&transport, NULL, step, &collected)) {
        return false;
    }
    dtc_monitor_poll(monitor, &transport, now_ms);
    collected.has_battery_v = true;
    collected.battery_v = obd_simulate_battery_voltage(step);

    gnss_fix_t position = gnss_simulate_fix(step);

    if (sample) {
        *sample = collected;
    }
    if (fix) {
        *fix = position;
    }
    int written = telemetry_format_json_v2(&collected, "simulated", &position,
                                           monitor->stored.codes[0], monitor->stored.count,
                                           buffer, size);
    return written >= 0 && (size_t)written < size;
}
