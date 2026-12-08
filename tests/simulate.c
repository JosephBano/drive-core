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

// telemetry-v2 con el mismo productor que el firmware. El intervalo de DTC se acorta
// a 5 s para que los 20 pasos recorran los escenarios de 0, 1 y 3 DTC.
static int emit_v2(void)
{
    dtc_monitor_t monitor;
    dtc_monitor_init(&monitor, 5000, 1000);

    for (unsigned step = 0; step < STEPS; ++step) {
        char line[512];
        if (!telemetry_simulate_v2(step, step * SAMPLE_MS, &monitor, NULL, NULL, line,
                                   sizeof line) ||
            puts(line) == EOF) {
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
