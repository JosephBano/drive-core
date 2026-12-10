#ifndef DRIVECORE_POWER_CTRL_H
#define DRIVECORE_POWER_CTRL_H

#include <stdbool.h>

// Configura DFS y light sleep automático del ESP32 (CONFIG_PM_ENABLE).
void power_ctrl_init(void);

// Cambia entre modo activo (CPU a frecuencia máxima, OLED encendida) y reposo (DFS al
// mínimo / light sleep permitido, OLED apagada).
void power_ctrl_set_sleep(bool sleeping);

bool power_ctrl_is_sleeping(void);

#endif
