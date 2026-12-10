#include "simulated_vehicle.h"

#include <string.h>

static vehicle_connection_t ensure(void *context, uint32_t now_ms, obd_protocol_t preferred,
                                   uint32_t *retry_ms)
{
    (void)now_ms;
    (void)preferred;
    (void)retry_ms;
    simulated_vehicle_t *vehicle = context;
    if (vehicle->connected) {
        return VEHICLE_READY;
    }
    vehicle->connected = true;
    return VEHICLE_CONNECTED;
}

static void suspend(void *context)
{
    ((simulated_vehicle_t *)context)->connected = false;
}

static size_t request(void *context, uint8_t service, const uint8_t *data, size_t data_len,
                      uint8_t *response, size_t capacity)
{
    simulated_vehicle_t *vehicle = context;
    if (!vehicle->connected || !vehicle->engine_on) {
        return 0;
    }
    if (service == 0x01 && data_len == 1 && data && data[0] == 0x00) {
        // Máscara de PIDs simulados: 05 (refrigerante), 0C (RPM) y 0D (velocidad).
        static const uint8_t supported[] = {0x41, 0x00, 0x08, 0x18, 0x00, 0x00};
        if (!response || capacity < sizeof supported) {
            return 0;
        }
        memcpy(response, supported, sizeof supported);
        return sizeof supported;
    }
    return obd_simulated_request(&vehicle->step, service, data, data_len, response, capacity);
}

static bool read_voltage(void *context, double *volts)
{
    if (!volts) {
        return false;
    }
    const simulated_vehicle_t *vehicle = context;
    *volts = vehicle->engine_on ? obd_simulate_battery_voltage(vehicle->step) : 12.4;
    return true;
}

vehicle_adapter_t simulated_vehicle_adapter(simulated_vehicle_t *vehicle)
{
    if (!vehicle) {
        return (vehicle_adapter_t){0};
    }
    return (vehicle_adapter_t){
        .context = vehicle,
        .transport = {.request = request, .context = vehicle},
        .ensure = ensure,
        .suspend = suspend,
        .read_voltage = read_voltage,
        .simulated = true,
    };
}
