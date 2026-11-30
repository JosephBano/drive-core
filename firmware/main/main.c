#include "telemetry.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

void app_main(void)
{
    TickType_t last_wake = xTaskGetTickCount();
    for (unsigned step = 0;; ++step) {
        telemetry_print_simulated(step);
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(1000));
    }
}
