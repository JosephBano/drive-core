#include "sync_proto.h"

#include <stdio.h>

int main(void)
{
    const char dtcs[][6] = {"P0133", "P0300"};
    const sync_device_status_t status = {
        .device_id = "drivecore-test",
        .firmware_version = "v1.0",
        .sd_ok = true,
        .gnss_fix = true,
        .pending_trips = 2,
        .active_dtcs = dtcs,
        .active_dtc_count = sizeof dtcs / sizeof dtcs[0],
    };
    char buffer[256];

    if (sync_format_status_json(&status, buffer, sizeof buffer) < 0) {
        return 1;
    }
    return puts(buffer) == EOF ? 1 : 0;
}
