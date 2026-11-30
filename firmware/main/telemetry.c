#include "telemetry.h"

#include "obd.h"
#include <stdio.h>

bool telemetry_collect_simulated(unsigned step, telemetry_sample_t *sample)
{
    if (!sample) {
        return false;
    }

    const uint8_t pids[] = {0x0C, 0x0D, 0x05};
    double values[sizeof pids];

    for (size_t i = 0; i < sizeof pids; ++i) {
        const uint8_t request[] = {0x01, pids[i]};
        uint8_t response[4];
        size_t length = obd_simulate(step, request, response);
        if (!obd_decode(pids[i], response, length, &values[i])) {
            return false;
        }
    }

    sample->sequence = step;
    sample->rpm = values[0];
    sample->speed_kmh = values[1];
    sample->coolant_c = values[2];
    return true;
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

bool telemetry_print_simulated(unsigned step)
{
    telemetry_sample_t sample;
    char line[160];

    if (!telemetry_collect_simulated(step, &sample)) {
        return false;
    }

    int written = telemetry_format_json(&sample, line, sizeof line);
    if (written < 0 || (size_t)written >= sizeof line) {
        return false;
    }

    return printf("%s\n", line) >= 0;
}
