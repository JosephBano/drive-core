#ifndef DRIVECORE_OBD_POLICY_H
#define DRIVECORE_OBD_POLICY_H

// Lista de servicios de diagnóstico que DriveCore puede enviar al vehículo.
// Es el único punto que decide; la tabla de referencia está en docs/seguridad.md
// y tests/obd_policy_test.c comprueba que ambos coinciden.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Lecturas ampliadas (19, 21, 22) con cualquier identificador: desactivadas hasta los perfiles
// verificados (M4.2). Las de J1979-2 no dependen de esta bandera.
#ifndef DRIVECORE_OBD_EXTENDED_SERVICES
#define DRIVECORE_OBD_EXTENDED_SERVICES 0
#endif

// true solo si el servicio está en la lista permitida con cualquier dato.
bool obd_service_allowed(uint8_t service);

// Lo mismo, más las lecturas legisladas de SAE J1979-2, que se reconocen por sus datos:
//   22 F4xx              un solo DID, equivalente al PID xx del servicio 01
//   19 42 33 <m> <s>     DTC de emisiones por máscara
//   19 55 33             DTC de emisiones permanentes
// Todo lo demás se rechaza, incluidos otros DID y subfunciones de 22 y 19.
bool obd_request_allowed(uint8_t service, const uint8_t *data, size_t length);

// Igual que obd_request_allowed, pero registra (log) y cuenta cada rechazo.
// El transporte debe llamarla antes de enviar cualquier solicitud.
bool obd_policy_authorize(uint8_t service, const uint8_t *data, size_t length);

// Número de solicitudes rechazadas desde el arranque.
unsigned long obd_policy_rejected_count(void);

#endif
