#ifndef DRIVECORE_ELM327_REPLY_H
#define DRIVECORE_ELM327_REPLY_H

// Respuesta del ELM327 a una solicitud OBD, con cabeceras (ATH1): separa lo que contestó
// cada ECU y quita la envoltura de transporte. En CAN es habitual que el motor y la
// transmisión respondan a la vez, y sin cabeceras no se sabría de quién es cada línea.
//
//   CAN 11 bits   7E8 06 4100BE3EB811        (3 dígitos, PCI de ISO-TP y datos)
//   CAN 29 bits   18DAF110 06 4100BE3EB811
//   KWP2000       86F111 4100BE3EB811 8E     (formato y longitud, destino, origen; suma)
//   ISO 9141, J1850  486B10 4100BE3EB811 xx
//
// Una línea con otra forma (p. ej. sin cabeceras, o J1939) es ELM327_ERR_FORMAT.

#include "elm327.h"

#include <stddef.h>
#include <stdint.h>

// ECU que respondieron, de menor a mayor dirección (el motor suele ser la primera):
// identificador CAN completo, o la dirección de origen en línea K y J1850. Si el ELM327
// respondió un texto (NO DATA...), devuelve el error que corresponde. ELM327_ERR_OVERFLOW
// si son más de max.
elm327_status_t elm327_reply_ecus(const char *raw, uint32_t *ecus, size_t max, size_t *count);

// Respuesta de una ECU, sin cabeceras: ISO-TP ensamblado en CAN; en línea K, sus mensajes
// uno tras otro. Un 7F xx 78 ("respuesta pendiente") se descarta si después llega otra.
elm327_status_t elm327_reply_from(const char *raw, uint32_t ecu, uint8_t *out, size_t capacity,
                                  size_t *length);

#endif
