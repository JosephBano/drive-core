#include "telemetry.h"

#include <stdio.h>

int main(void)
{
    for (unsigned step = 0; step < 20; ++step) {
        char line[160];
        if (!telemetry_format_simulated(step, line, sizeof line) || puts(line) == EOF) {
            return 1;
        }
    }
    return 0;
}
