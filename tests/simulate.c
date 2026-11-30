#include "telemetry.h"

int main(void)
{
    for (unsigned step = 0; step < 20; ++step) {
        if (!telemetry_print_simulated(step)) {
            return 1;
        }
    }
    return 0;
}
