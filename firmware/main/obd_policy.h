#ifndef DRIVECORE_OBD_POLICY_H
#define DRIVECORE_OBD_POLICY_H

// Lista de servicios de diagnóstico que DriveCore puede enviar al vehículo.
// Es el único punto que decide; la tabla de referencia está en docs/seguridad.md
// y tests/obd_policy_test.c comprueba que ambos coinciden.

#include <stdbool.h>
#include <stdint.h>

// Lecturas ampliadas (19, 21, 22): desactivadas hasta M4.
#ifndef DRIVECORE_OBD_EXTENDED_SERVICES
#define DRIVECORE_OBD_EXTENDED_SERVICES 0
#endif

#define OBD_SERVICE_CURRENT_DATA 0x01

// true solo si el servicio está en la lista permitida; todo lo demás se rechaza.
bool obd_service_allowed(uint8_t service);

// Igual que obd_service_allowed, pero registra (log) y cuenta cada rechazo.
// El transporte debe llamarla antes de enviar cualquier solicitud.
bool obd_policy_authorize(uint8_t service);

// Número de solicitudes rechazadas desde el arranque.
unsigned long obd_policy_rejected_count(void);

#endif
