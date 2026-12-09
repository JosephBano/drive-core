#include "alerts.h"

#include <assert.h>
#include <string.h>

static void expect_alert(const alerts_config_t *config, double rpm, double coolant_c,
                         const char *dtc, const char *reason)
{
    const alert_t alert = alerts_evaluate(config, rpm, coolant_c, dtc);
    assert(alert.active == (reason[0] != '\0'));
    assert(strcmp(alert.reason, reason) == 0);
}

int main(void)
{
    // Demostración (Wokwi): umbrales que el ciclo simulado alcanza.
    const alerts_config_t demo = ALERTS_CONFIG_DEMO;
    expect_alert(&demo, 2599.75, 84, NULL, "");
    expect_alert(&demo, 2600, 84, NULL, "RPM ALTA");
    expect_alert(&demo, 2599.75, 85, NULL, "TEMP ALTA");
    expect_alert(&demo, 2600, 85, NULL, "TEMP+RPM");
    expect_alert(&demo, 2600, 85, "P0118", "DTC:P0118");
    expect_alert(&demo, 800, 70, "P0300", "DTC:P0300");
    expect_alert(&demo, 800, 70, NULL, "");

    // Vehículo real (NULL = ALERTS_CONFIG_VEHICLE): el motor caliente (90 °C, Aveo
    // 2026-12-09) y el régimen alto no avisan; el sobrecalentamiento y los DTC sí.
    expect_alert(NULL, 2600, 90, NULL, "");
    expect_alert(NULL, 6500, 104.9, NULL, "");
    expect_alert(NULL, 800, 105, NULL, "TEMP ALTA");
    expect_alert(NULL, 800, 90, "P0300", "DTC:P0300");
    return 0;
}
