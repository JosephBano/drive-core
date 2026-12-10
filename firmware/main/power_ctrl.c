#include "power_ctrl.h"

#include "hal_buzzer.h"
#include "hal_display.h"

#include "esp_log.h"
#include "esp_pm.h"

static const char *TAG = "power_ctrl";

static esp_pm_lock_handle_t active_cpu_lock = NULL;
static esp_pm_lock_handle_t active_sleep_lock = NULL;
static bool in_sleep = false;

void power_ctrl_init(void)
{
#if CONFIG_PM_ENABLE
    esp_pm_config_t pm_cfg = {
        .max_freq_mhz = 240,
        .min_freq_mhz = 40,
#if CONFIG_FREERTOS_USE_TICKLESS_IDLE
        .light_sleep_enable = true,
#else
        .light_sleep_enable = false,
#endif
    };
    esp_err_t err = esp_pm_configure(&pm_cfg);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_pm_configure falló (%s)", esp_err_to_name(err));
    }
    if (esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "drivecore_cpu", &active_cpu_lock) == ESP_OK) {
        esp_pm_lock_acquire(active_cpu_lock);
    }
    if (esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "drivecore_nosleep", &active_sleep_lock) ==
        ESP_OK) {
        esp_pm_lock_acquire(active_sleep_lock);
    }
    ESP_LOGI(TAG, "PM configurado (DFS 40..240 MHz, light_sleep=%s)",
             pm_cfg.light_sleep_enable ? "on" : "off");
#endif
    in_sleep = false;
}

void power_ctrl_set_sleep(bool sleeping)
{
    if (in_sleep == sleeping) {
        return;
    }
    in_sleep = sleeping;
    if (sleeping) {
        hal_buzzer_stop();
        hal_display_set_power(false);
#if CONFIG_PM_ENABLE
        if (active_cpu_lock) {
            esp_pm_lock_release(active_cpu_lock);
        }
        if (active_sleep_lock) {
            esp_pm_lock_release(active_sleep_lock);
        }
#endif
        ESP_LOGI(TAG, "Modo bajo consumo ACTIVO (OLED OFF, DFS/light-sleep liberados)");
    } else {
#if CONFIG_PM_ENABLE
        if (active_sleep_lock) {
            esp_pm_lock_acquire(active_sleep_lock);
        }
        if (active_cpu_lock) {
            esp_pm_lock_acquire(active_cpu_lock);
        }
#endif
        hal_display_set_power(true);
        ESP_LOGI(TAG, "Modo normal ACTIVO (OLED ON, CPU máxima)");
    }
}

bool power_ctrl_is_sleeping(void)
{
    return in_sleep;
}
