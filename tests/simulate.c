#include "dtc_monitor.h"
#include "gnss.h"
#include "telemetry.h"

#include <stdio.h>
#include <string.h>

enum { STEPS = 20, SAMPLE_MS = 1000 };

static int emit_v1(void)
{
    for (unsigned step = 0; step < STEPS; ++step) {
        char line[160];
        if (!telemetry_format_simulated(step, line, sizeof line) || puts(line) == EOF) {
            return 1;
        }
    }
    return 0;
}

// telemetry-v2 con el mismo productor que el firmware: transporte simulado,
// GNSS simulado y DTC leídos con dtc_monitor. El intervalo de DTC se acorta a 5 s
// para que los 20 pasos recorran los escenarios de 0, 1 y 3 DTC.
static int emit_v2(void)
{
    dtc_monitor_t monitor;
    dtc_monitor_init(&monitor, 5000, 1000);

    for (unsigned step = 0; step < STEPS; ++step) {
        const obd_transport_t transport = {obd_simulated_request, &step};
        telemetry_sample_t sample;
        if (!telemetry_collect(&transport, step, &sample)) {
            return 1;
        }
        dtc_monitor_poll(&monitor, &transport, step * SAMPLE_MS);

        gnss_fix_t fix = {false, 0.0, 0.0, 0.0};
        char nmea[128];
        if (gnss_simulate_rmc(step, nmea, sizeof nmea) == 0 || !gnss_parse_rmc(nmea, &fix)) {
            fix.valid = false;
        }

        char line[512];
        int written = telemetry_format_json_v2(&sample, "simulated", &fix, monitor.stored.codes[0],
                                               monitor.stored.count, line, sizeof line);
        if (written < 0 || (size_t)written >= sizeof line || puts(line) == EOF) {
            return 1;
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--v2") == 0) {
        return emit_v2();
    }
    if (argc != 1) {
        fputs("Uso: simulate [--v2]\n", stderr);
        return 2;
    }
    return emit_v1();
}
