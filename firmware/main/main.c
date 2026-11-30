#include "telemetry.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdio.h>

void app_main(void)
{
    TickType_t last_wake = xTaskGetTickCount();
    for (unsigned step = 0;; ++step) {
        char line[160];
        if (telemetry_format_simulated(step, line, sizeof line)) {
            puts(line);
        }
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(1000));
    }
}
