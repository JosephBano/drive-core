#include "gnss_uart.h"

#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#define GNSS_UART UART_NUM_2
#define GNSS_RX_GPIO 16
#define GNSS_BAUD 9600
#define GNSS_RX_BUFFER 1024
#define GNSS_TASK_STACK 4096
#define GNSS_TASK_PRIORITY 5
// El receptor informa una vez por segundo: tolera unas pocas sentencias perdidas.
#define GNSS_MAX_AGE_MS 5000

static const char *TAG = "gnss_uart";
static gnss_reader_t reader;
static SemaphoreHandle_t lock; // NULL si el receptor no se pudo iniciar

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000LL);
}

static void gnss_task(void *arg)
{
    (void)arg;
    uint8_t data[64];
    for (;;) {
        // Espera el primer byte sin límite y toma los que ya llegaron con él.
        int count = uart_read_bytes(GNSS_UART, data, 1, portMAX_DELAY);
        if (count != 1) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        const int more = uart_read_bytes(GNSS_UART, data + 1, sizeof data - 1, 0);
        if (more > 0) {
            count += more;
        }
        xSemaphoreTake(lock, portMAX_DELAY);
        gnss_reader_feed(&reader, data, (size_t)count, now_ms());
        xSemaphoreGive(lock);
    }
}

bool gnss_uart_init(void)
{
    const uart_config_t config = {
        .baud_rate = GNSS_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        // No cambia con el escalado de frecuencia (power_ctrl), a diferencia del reloj APB.
        .source_clk = UART_SCLK_REF_TICK,
    };
    gnss_reader_init(&reader, GNSS_MAX_AGE_MS);
    esp_err_t err = uart_driver_install(GNSS_UART, GNSS_RX_BUFFER, 0, 0, NULL, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "GNSS desactivado: %s", esp_err_to_name(err));
        return false;
    }
    err = uart_param_config(GNSS_UART, &config);
    if (err == ESP_OK) {
        err = uart_set_pin(GNSS_UART, UART_PIN_NO_CHANGE, GNSS_RX_GPIO, UART_PIN_NO_CHANGE,
                           UART_PIN_NO_CHANGE);
    }
    SemaphoreHandle_t mutex = err == ESP_OK ? xSemaphoreCreateMutex() : NULL;
    if (mutex) {
        lock = mutex;
        if (xTaskCreate(gnss_task, "gnss", GNSS_TASK_STACK, NULL, GNSS_TASK_PRIORITY, NULL) ==
            pdPASS) {
            return true;
        }
        lock = NULL;
        vSemaphoreDelete(mutex);
    }
    ESP_LOGE(TAG, "GNSS desactivado: %s", err == ESP_OK ? "sin memoria" : esp_err_to_name(err));
    uart_driver_delete(GNSS_UART);
    return false;
}

gnss_state_t gnss_uart_get(gnss_fix_t *fix)
{
    if (!lock) {
        if (fix) {
            *fix = (gnss_fix_t){0};
        }
        return GNSS_NO_DATA;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    const gnss_state_t state = gnss_reader_get(&reader, now_ms(), fix);
    xSemaphoreGive(lock);
    return state;
}
