#include "alerts.h"

#include <stdio.h>
#include <string.h>

alert_t alerts_evaluate(const alerts_config_t *config, double rpm, double coolant_c,
                        const char *first_dtc)
{
    static const alerts_config_t vehicle = ALERTS_CONFIG_VEHICLE;
    if (!config) {
        config = &vehicle;
    }
    alert_t alert = {0};
    if (first_dtc && first_dtc[0]) {
        alert.active = true;
        snprintf(alert.reason, sizeof alert.reason, "DTC:%.5s", first_dtc);
        return alert;
    }

    const bool high_temp = coolant_c >= config->coolant_max_c;
    const bool high_rpm = config->rpm_max > 0.0 && rpm >= config->rpm_max;
    if (high_temp || high_rpm) {
        alert.active = true;
        const char *reason = high_temp && high_rpm ? "TEMP+RPM" :
                             high_temp ? "TEMP ALTA" : "RPM ALTA";
        strcpy(alert.reason, reason);
    }
    return alert;
}
