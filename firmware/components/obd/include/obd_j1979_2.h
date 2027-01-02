#ifndef DRIVECORE_OBD_J1979_2_H
#define DRIVECORE_OBD_J1979_2_H

// SAE J1979-2 (OBD sobre UDS): los vehículos más nuevos ya no responden a los servicios
// clásicos. Este transporte recibe las mismas solicitudes de siempre, las envía como UDS y
// devuelve la respuesta con la forma clásica, así que el resto del firmware no cambia:
//
//   01 <pid>   22 F4 <pid>      (las máscaras 01 00, 01 20... son 22 F400, 22 F420...)
//   03         19 42 33 08 1E   DTC confirmados
//   07         19 42 33 04 1E   DTC pendientes
//   0A         19 55 33         DTC permanentes
//
// Un DTC de UDS trae 3 bytes; el tercero (tipo de falla) se pierde. Los demás servicios no se
// envían y cuentan como "sin respuesta": el VIN (22 F802) queda ausente.

#include "obd.h"

typedef struct {
    obd_transport_t inner;
    uint8_t buffer[256]; // respuestas UDS, más largas que las clásicas; fuera de la pila
} obd_j1979_2_t;

// Las solicitudes UDS salen por inner, que conserva su cadencia; la política se aplica a la
// solicitud real. self debe vivir tanto como el transporte y no se mueve.
obd_transport_t obd_j1979_2_transport(obd_j1979_2_t *self, obd_transport_t inner);

#endif
