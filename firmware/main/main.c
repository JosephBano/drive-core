#include "dtc_monitor.h"
#include "telemetry.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdio.h>

// DTC cada 5 s para que el ciclo simulado de 20 pasos muestre 0, 1 y 3 DTC.
#define SIM_DTC_INTERVAL_MS 5000

// Estáticos para no cargar la pila de la tarea principal.
static dtc_monitor_t dtc_state;
static char line[512];

void app_main(void)
{
    dtc_monitor_init(&dtc_state, SIM_DTC_INTERVAL_MS, SIM_DTC_INTERVAL_MS);
    TickType_t last_wake = xTaskGetTickCount();
    for (unsigned step = 0;; ++step) {
        uint32_t now_ms = (uint32_t)pdTICKS_TO_MS(xTaskGetTickCount());
        if (telemetry_simulate_v2(step, now_ms, &dtc_state, NULL, NULL, line, sizeof line)) {
            puts(line);
        }
        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(1000));
    }
}
