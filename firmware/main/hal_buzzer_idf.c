#include "hal_buzzer_idf.h"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define BUZZER_GPIO 25
#define MUTE_GPIO 26
#define BUZZER_TIMER LEDC_TIMER_0
#define BUZZER_MODE LEDC_LOW_SPEED_MODE
#define BUZZER_CHANNEL LEDC_CHANNEL_0
#define BUZZER_DUTY_RES LEDC_TIMER_10_BIT
#define BUZZER_DUTY_ON 512

static bool buzzer_ready = false;

static void tone_start(uint32_t freq_hz)
{
    if (!buzzer_ready) {
        return;
    }
    ledc_set_freq(BUZZER_MODE, BUZZER_TIMER, freq_hz);
    ledc_set_duty(BUZZER_MODE, BUZZER_CHANNEL, BUZZER_DUTY_ON);
    ledc_update_duty(BUZZER_MODE, BUZZER_CHANNEL);
}

void hal_buzzer_init(void)
{
    gpio_config_t mute_cfg = {
        .pin_bit_mask = 1ULL << MUTE_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&mute_cfg);

    ledc_timer_config_t timer_cfg = {
        .speed_mode = BUZZER_MODE,
        .duty_resolution = BUZZER_DUTY_RES,
        .timer_num = BUZZER_TIMER,
        .freq_hz = 2000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    if (ledc_timer_config(&timer_cfg) != ESP_OK) {
        return;
    }

    ledc_channel_config_t ch_cfg = {
        .gpio_num = BUZZER_GPIO,
        .speed_mode = BUZZER_MODE,
        .channel = BUZZER_CHANNEL,
        .timer_sel = BUZZER_TIMER,
        .duty = 0,
        .hpoint = 0,
    };
    if (ledc_channel_config(&ch_cfg) != ESP_OK) {
        return;
    }
    buzzer_ready = true;
}

bool hal_buzzer_is_muted(void)
{
    return gpio_get_level(MUTE_GPIO) == 0;
}

void hal_buzzer_stop(void)
{
    if (!buzzer_ready) {
        return;
    }
    ledc_set_duty(BUZZER_MODE, BUZZER_CHANNEL, 0);
    ledc_update_duty(BUZZER_MODE, BUZZER_CHANNEL);
}

void hal_buzzer_play_startup(void)
{
    if (hal_buzzer_is_muted()) {
        return;
    }
    tone_start(2000);
    vTaskDelay(pdMS_TO_TICKS(80));
    hal_buzzer_stop();
}

void hal_buzzer_update_alert(bool active, bool muted)
{
    if (active && !muted) {
        tone_start(2500);
        vTaskDelay(pdMS_TO_TICKS(120));
        hal_buzzer_stop();
    } else {
        hal_buzzer_stop();
    }
}
