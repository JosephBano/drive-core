#include "elm327.h"
#include "sync_proto.h"

#include <stdio.h>

// Emite dos estados: antes de identificar el vehículo y con VIN y protocolo detectados.
int main(void)
{
    const char dtcs[][6] = {"P0133", "P0300"};
    sync_device_status_t status = {
        .device_id = "drivecore-test",
        .firmware_version = "v1.0",
        .sd_ok = true,
        .gnss_fix = true,
        .pending_trips = 2,
        .active_dtcs = dtcs,
        .active_dtc_count = sizeof dtcs / sizeof dtcs[0],
    };
    char buffer[320];

    for (int identified = 0; identified <= 1; ++identified) {
        if (identified) {
            status.obd_reading = true;
            status.vin = "1D4GP00R55B123456";
            status.protocol = elm327_protocol_id(ELM327_PROTOCOL_ISO14230_4_KWP_FAST);
        }
        if (sync_format_status_json(&status, buffer, sizeof buffer) < 0 || puts(buffer) == EOF) {
            return 1;
        }
    }
    return 0;
}
