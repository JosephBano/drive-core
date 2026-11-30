#include "telemetry.h"

#include <stdio.h>

bool telemetry_collect(const obd_transport_t *transport, unsigned sequence, telemetry_sample_t *sample)
{
    if (!transport || !transport->request_pid || !sample) {
        return false;
    }

    const uint8_t pids[] = {0x0C, 0x0D, 0x05};
    double values[sizeof pids];

    for (size_t i = 0; i < sizeof pids; ++i) {
        uint8_t response[4];
        size_t length = transport->request_pid(transport->context, pids[i], response, sizeof response);
        if (length > sizeof response || !obd_decode(pids[i], response, length, &values[i])) {
            return false;
        }
    }

    sample->sequence = sequence;
    sample->rpm = values[0];
    sample->speed_kmh = values[1];
    sample->coolant_c = values[2];
    return true;
}

bool telemetry_collect_simulated(unsigned step, telemetry_sample_t *sample)
{
    const obd_transport_t transport = {obd_simulated_request_pid, &step};
    return telemetry_collect(&transport, step, sample);
}

int telemetry_format_json(const telemetry_sample_t *sample, char *buffer, size_t size)
{
    if (!sample || !buffer || size == 0) {
        return -1;
    }

    return snprintf(buffer, size,
                    "{\"version\":1,\"source\":\"simulated\",\"sequence\":%u,"
                    "\"rpm\":%.2f,\"speed_kmh\":%.0f,\"coolant_c\":%.0f}",
                    sample->sequence, sample->rpm, sample->speed_kmh, sample->coolant_c);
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
