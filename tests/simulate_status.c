#include "elm327.h"
#include "sync_proto.h"

#include <stdio.h>

// Emite dos estados: antes de identificar el vehículo y con VIN, protocolo y PIDs soportados.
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
    // Aveo 2014: máscaras BE3EB811 y C0000000.
    const uint8_t pids[] = {0x01, 0x03, 0x04, 0x05, 0x06, 0x07, 0x0B, 0x0C, 0x0D, 0x0E,
                            0x0F, 0x11, 0x13, 0x14, 0x15, 0x1C, 0x20, 0x21, 0x22};
    obd_pid_set_t supported = {{0}};
    for (size_t i = 0; i < sizeof pids; ++i) {
        obd_pid_set_add(&supported, pids[i]);
    }
    char buffer[SYNC_STATUS_JSON_MAX];

    for (int identified = 0; identified <= 1; ++identified) {
        if (identified) {
            status.obd_reading = true;
            status.vin = "1D4GP00R55B123456";
            status.supported_pids = &supported;
            status.protocol = elm327_protocol_id(ELM327_PROTOCOL_ISO14230_4_KWP_FAST);
        }
        if (sync_format_status_json(&status, buffer, sizeof buffer) < 0 || puts(buffer) == EOF) {
            return 1;
        }
    }
    return 0;
}
