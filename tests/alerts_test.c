#include "alerts.h"

#include <assert.h>
#include <string.h>

static void expect_alert(double rpm, double coolant_c, const char *dtc, const char *reason)
{
    const alert_t alert = alerts_evaluate(rpm, coolant_c, dtc);
    assert(alert.active == (reason[0] != '\0'));
    assert(strcmp(alert.reason, reason) == 0);
}

int main(void)
{
    expect_alert(2599.75, 84, NULL, "");
    expect_alert(2600, 84, NULL, "RPM ALTA");
    expect_alert(2599.75, 85, NULL, "TEMP ALTA");
    expect_alert(2600, 85, NULL, "TEMP+RPM");
    expect_alert(2600, 85, "P0118", "DTC:P0118");
    expect_alert(800, 70, "P0300", "DTC:P0300");
    expect_alert(800, 70, NULL, "");
    return 0;
}
