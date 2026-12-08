#ifndef DRIVECORE_HAL_OLED_H
#define DRIVECORE_HAL_OLED_H

#include "alerts.h"

namespace hal_oled {
enum class MobileState {
    Offline,
    Connecting,
    ConnectedSyncing
};

struct Status {
    bool sd_ready;
    bool obd_reading;
    bool obd_pulse;
    bool gnss_has_fix;
    bool audio_muted;
    MobileState mobile_state;
    alert_t alert;
    // Protocolo OBD (elm327_protocol_label, hasta 5 caracteres); nullptr = sin detectar.
    const char *protocol_label;
    // Reposo con motor apagado (power_monitor): sospecha y reposo sin consultas OBD.
    bool engine_off_suspected;
    bool sleeping;
};

void begin(const char *firmware_version);
void render(const char *firmware_version, const Status &status);
}

#endif
