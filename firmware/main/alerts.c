#include "alerts.h"

#include <stdio.h>
#include <string.h>

static const double RPM_THRESHOLD = 2600.0;
static const double COOLANT_THRESHOLD = 85.0;

alert_t alerts_evaluate(double rpm, double coolant_c, const char *first_dtc)
{
    alert_t alert = {0};
    if (first_dtc && first_dtc[0]) {
        alert.active = true;
        snprintf(alert.reason, sizeof alert.reason, "DTC:%.5s", first_dtc);
        return alert;
    }

    const bool high_temp = coolant_c >= COOLANT_THRESHOLD;
    const bool high_rpm = rpm >= RPM_THRESHOLD;
    if (high_temp || high_rpm) {
        alert.active = true;
        const char *reason = high_temp && high_rpm ? "TEMP+RPM" :
                             high_temp ? "TEMP ALTA" : "RPM ALTA";
        strcpy(alert.reason, reason);
    }
    return alert;
}
