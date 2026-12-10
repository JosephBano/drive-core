#ifndef DRIVECORE_HAL_OLED_IDF_H
#define DRIVECORE_HAL_OLED_IDF_H

#include "alerts.h"

#include <stdbool.h>

typedef struct {
    bool obd_reading;
    bool obd_pulse;
    bool engine_off_suspected;
    bool sleeping;
    bool audio_muted;
    bool bt_connected;
    bool sd_ready;
    bool simulated;
    const char *protocol_label;
    alert_t alert;
} hal_oled_status_t;

// Inicializa el bus I2C (GPIO 21 SDA, GPIO 22 SCL) y la pantalla SSD1306 en 0x3C.
bool hal_oled_init(const char *firmware_version);

// Enciende (true, 0xAF) o apaga (false, 0xAE) el panel OLED para ahorrar energía en reposo.
void hal_oled_set_power(bool on);

// Dibuja la pantalla de estado actual.
void hal_oled_render(const char *firmware_version, const hal_oled_status_t *status);

// Devuelve true si la OLED respondió durante la inicialización.
bool hal_oled_is_ready(void);

#endif
