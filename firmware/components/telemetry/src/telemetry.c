#include "telemetry.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

bool telemetry_collect(const obd_transport_t *transport, const obd_pids_t *pids,
                       unsigned sequence, telemetry_sample_t *sample)
{
    if (!transport || !transport->request || !sample) {
        return false;
    }

    // Las RPM (la primera) se piden siempre: de ellas depende el reposo.
    const uint8_t wanted[] = {0x0C, 0x0D, 0x05};
    double values[sizeof wanted] = {0};
    bool partial = false;

    for (size_t i = 0; i < sizeof wanted; ++i) {
        uint8_t response[4];
        size_t length;
        if (i > 0 && !obd_pid_supported(pids, wanted[i])) {
            partial = true;
            continue;
        }
        if (obd_request_pid(transport, wanted[i], response, sizeof response, &length) != OBD_OK ||
            !obd_decode(wanted[i], response, length, &values[i])) {
            return false;
        }
    }

    sample->sequence = sequence;
    sample->rpm = values[0];
    sample->speed_kmh = values[1];
    sample->coolant_c = values[2];
    sample->has_battery_v = false;
    sample->battery_v = 0.0;
    sample->partial = partial;
    return true;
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
    // Voltaje simulado: el alternador carga más con más carga del motor (13,6–14,1 V).
    unsigned phase = step % 20;
    unsigned load = phase <= 10 ? phase : 20 - phase;
    collected.has_battery_v = true;
    collected.battery_v = 13.6 + 0.1 * (double)(load / 2);

    gnss_fix_t position = {false, 0.0, 0.0, 0.0};
    char nmea[128];
    if (gnss_simulate_rmc(step, nmea, sizeof nmea) == 0 || !gnss_parse_rmc(nmea, &position)) {
        position.valid = false;
    }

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
