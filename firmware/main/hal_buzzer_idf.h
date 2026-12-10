#ifndef DRIVECORE_HAL_BUZZER_IDF_H
#define DRIVECORE_HAL_BUZZER_IDF_H

#include <stdbool.h>

// Buzzer PWM (LEDC) en GPIO 25 y control de silencio en GPIO 26 (LOW = silencio).
void hal_buzzer_init(void);
bool hal_buzzer_is_muted(void);
void hal_buzzer_play_startup(void);
void hal_buzzer_update_alert(bool active, bool muted);
void hal_buzzer_stop(void);

#endif
