#ifndef DRIVECORE_DEVICE_CONFIG_H
#define DRIVECORE_DEVICE_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

enum { DEVICE_TELEMETRY_V2 = 2, DEVICE_TELEMETRY_V3 = 3 };

typedef struct {
    bool has_mac;
    uint8_t mac[6];
    // Si es true, desconecta Bluetooth SPP durante REPOSO para permitir light sleep profundo.
    bool bt_sleep;
    uint8_t telemetry_version;
    // Guarda en la microSD cada intercambio con el ELM327 (contiene el VIN).
    bool capture;
} device_config_t;

bool device_config_load(device_config_t *cfg);
bool device_config_save_mac(const uint8_t mac[6]);
bool device_config_clear_mac(void);
bool device_config_save_bt_sleep(bool bt_sleep);
bool device_config_save_telemetry_version(uint8_t version);
bool device_config_save_capture(bool capture);
// Reserva y guarda un número de arranque antes de usarlo en un viaje v3.
bool device_config_reserve_telemetry_boot(uint32_t *number);

bool device_config_parse_mac(const char *text, uint8_t out_mac[6]);
void device_config_format_mac(const uint8_t mac[6], char out[18]);

#endif
