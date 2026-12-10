#ifndef DRIVECORE_OBD_PIDS_H
#define DRIVECORE_OBD_PIDS_H

// PIDs del servicio 01 que implementa el vehículo. Cada ECU los informa con máscaras
// encadenadas: 01 00 para 01-20, 01 20 para 21-40... mientras el último bit de cada bloque
// anuncie el siguiente.

#include "obd.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Un bit por PID.
typedef struct {
    uint8_t bits[32];
} obd_pid_set_t;

void obd_pid_set_add(obd_pid_set_t *set, uint8_t pid);
bool obd_pid_set_has(const obd_pid_set_t *set, uint8_t pid);

typedef struct {
    uint32_t ecu; // 0 si el transporte no la distingue
    obd_pid_set_t pids;
} obd_ecu_pids_t;

typedef struct {
    bool known;      // se leyó al menos el primer bloque
    bool complete;   // se leyeron todos los bloques anunciados
    size_t ecu_count;
    obd_ecu_pids_t ecus[OBD_MAX_ECUS];
    obd_pid_set_t all; // los que implementa alguna ECU
} obd_pids_t;

// Lee las máscaras (de 1 a 8 solicitudes). Si falla la primera, pids queda desconocido y
// devuelve su estado; si falla una posterior, OBD_OK con lo leído y complete en false.
obd_status_t obd_discover_pids(const obd_transport_t *transport, obd_pids_t *pids);

// ¿Conviene pedir este PID? Con la lista desconocida (o NULL), siempre.
bool obd_pid_supported(const obd_pids_t *pids, uint8_t pid);

#endif
