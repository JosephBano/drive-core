#ifndef DRIVECORE_BT_SPP_STREAM_H
#define DRIVECORE_BT_SPP_STREAM_H

#include "elm327_stream.h"

#include <stdbool.h>
#include <stdint.h>

// Inicializa Bluetooth Clásico (Bluedroid + SPP) para conectarse al adaptador ELM327 en remote_mac.
bool bt_spp_stream_init(const uint8_t remote_mac[6]);

// Devuelve un elm327_stream_t respaldado por el enlace Bluetooth SPP.
elm327_stream_t bt_spp_stream_interface(void);

// Cierra la conexión SPP actual (p. ej. al entrar en reposo profundo).
void bt_spp_stream_disconnect(void);

bool bt_spp_stream_is_connected(void);

#endif
