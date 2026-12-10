#ifndef DRIVECORE_OBD_H
#define DRIVECORE_OBD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "obd_params.h" // generado desde vehicle-db/ (tools/gen_params.py)

// Bytes de datos que admite una solicitud, además del servicio (trama única).
#define OBD_MAX_REQUEST_DATA 6

// Identificador de respuesta negativa: 7F <servicio> <NRC>.
#define OBD_NEGATIVE_RESPONSE 0x7F

typedef enum {
    OBD_OK = 0,
    OBD_ERR_ARGUMENT,    // parámetros inválidos; no se envió nada
    OBD_ERR_REJECTED,    // la política bloqueó el servicio; no se envió nada
    OBD_ERR_NO_RESPONSE, // el transporte falló o no hubo respuesta
    OBD_ERR_NEGATIVE,    // respuesta negativa 7F <servicio> <NRC> (NRC en response[2])
    OBD_ERR_MALFORMED    // respuesta truncada, desbordada o de otro servicio
} obd_status_t;

// Protocolos del vehículo, independientes de los códigos de cada adaptador.
typedef enum {
    OBD_PROTOCOL_UNKNOWN = 0, // aún no detectado
    OBD_PROTOCOL_J1850_PWM,
    OBD_PROTOCOL_J1850_VPW,
    OBD_PROTOCOL_ISO9141_2,
    OBD_PROTOCOL_ISO14230_4_KWP_5BAUD,
    OBD_PROTOCOL_ISO14230_4_KWP_FAST,
    OBD_PROTOCOL_ISO15765_4_CAN_11_500,
    OBD_PROTOCOL_ISO15765_4_CAN_29_500,
    OBD_PROTOCOL_ISO15765_4_CAN_11_250,
    OBD_PROTOCOL_ISO15765_4_CAN_29_250,
    OBD_PROTOCOL_SAE_J1939,
    OBD_PROTOCOL_USER1_CAN,
    OBD_PROTOCOL_USER2_CAN
} obd_protocol_t;

// Identificador estable para contratos y memoria de protocolos. NULL si es desconocido.
const char *obd_protocol_id(obd_protocol_t protocol);

// Protocolo a partir de su identificador estable; UNKNOWN si no existe.
obd_protocol_t obd_protocol_from_id(const char *id);

// Etiqueta de hasta 5 caracteres para la OLED; "?" si es desconocido.
const char *obd_protocol_label(obd_protocol_t protocol);

// Como máximo responden 8 ECU a una solicitud (ISO 15765-4).
#define OBD_MAX_ECUS 8

// Lo que respondió una ECU: su parte del búfer de respuestas.
typedef struct {
    uint32_t ecu; // identificador CAN o dirección de origen; 0 si el transporte no la distingue
    size_t offset;
    size_t length;
} obd_reply_t;

typedef struct {
    // Envía servicio + datos y copia la respuesta de aplicación (sin envoltura de
    // transporte) en response. Devuelve su longitud, o cero si falla.
    // Si respondieron varias ECU, elige una. No llamar directamente: obd_request() aplica
    // la política antes.
    size_t (*request)(void *context, uint8_t service, const uint8_t *data, size_t data_len,
                      uint8_t *response, size_t capacity);
    void *context;
    // Opcional: lo mismo, pero con la respuesta de cada ECU por separado, una tras otra en
    // buffer. Devuelve cuántas hay, o cero si falla.
    size_t (*request_all)(void *context, uint8_t service, const uint8_t *data, size_t data_len,
                          uint8_t *buffer, size_t capacity, obd_reply_t *replies,
                          size_t max_replies);
} obd_transport_t;

// Envía una solicitud si la política la permite y valida la respuesta: positiva
// (servicio + 0x40) o negativa (7F). *length recibe la longitud de la respuesta
// para OBD_OK y OBD_ERR_NEGATIVE, y cero en los demás casos.
obd_status_t obd_request(const obd_transport_t *transport, uint8_t service, const uint8_t *data,
                         size_t data_len, uint8_t *response, size_t capacity, size_t *length);

// Como obd_request, pero con la respuesta de cada ECU: en CAN, motor y transmisión contestan
// a menudo a la vez. OBD_OK deja en replies solo las positivas; OBD_ERR_NEGATIVE, si todas lo
// son, las deja todas. Si alguna no es válida, OBD_ERR_MALFORMED y *count cero: no se informa
// una lectura a medias. Sin request_all en el transporte, es una sola respuesta.
obd_status_t obd_request_all(const obd_transport_t *transport, uint8_t service,
                             const uint8_t *data, size_t data_len, uint8_t *buffer,
                             size_t capacity, obd_reply_t replies[OBD_MAX_ECUS], size_t *count);

// Servicio 01 para un PID; además exige el eco del PID en la respuesta.
obd_status_t obd_request_pid(const obd_transport_t *transport, uint8_t pid, uint8_t *response,
                             size_t capacity, size_t *length);

// Decodifican una respuesta OBD-II, ya sin la envoltura de transporte, según la tabla de
// vehicle-db/. Devuelven false, sin tocar *value, si no corresponde o le faltan bytes.
bool obd_decode_param(obd_param_t param, const uint8_t *response, size_t length, double *value);
// Servicio 01 por PID. También false si el PID lleva varios parámetros: usar obd_decode_param.
bool obd_decode(uint8_t pid, const uint8_t *response, size_t length, double *value);

size_t obd_simulate(unsigned step, const uint8_t request[2], uint8_t response[4]);

// Voltaje simulado con el alternador en marcha, en función de la fase del recorrido.
double obd_simulate_battery_voltage(unsigned step);

// Transporte simulado; el contexto apunta al paso de simulación (unsigned).
// Responde a los servicios 01, 03, 07 y 0A; a los demás, con 7F <servicio> 11.
size_t obd_simulated_request(void *context, uint8_t service, const uint8_t *data,
                             size_t data_len, uint8_t *response, size_t capacity);

// Información del vehículo (servicio 09): VIN de 17 caracteres (ISO 3779).
#define OBD_SERVICE_VEHICLE_INFO 0x09
#define OBD_VIN_LENGTH 17

// Extrae el VIN de la respuesta 49 02 de una ECU, sin envoltura de transporte:
// CAN (49 02 01 + 17 bytes, ya ensamblado) o línea K (5 mensajes 49 02 <1..5> de
// 4 bytes, con 00 de relleno al inicio). Exige 17 caracteres de A-Z/0-9 sin I, O ni Q.
// vin recibe el VIN terminado en '\0', o "" si la respuesta no es válida.
bool obd_parse_vin(const uint8_t *response, size_t length, char vin[OBD_VIN_LENGTH + 1]);

// Pide 09 02. OBD_OK con un VIN válido; OBD_ERR_NO_RESPONSE u OBD_ERR_NEGATIVE si el
// vehículo no lo informa (muchos KWP2000 antiguos): el VIN queda ausente, no es un fallo;
// OBD_ERR_MALFORMED si la respuesta no contiene un VIN válido.
obd_status_t obd_read_vin(const obd_transport_t *transport, char vin[OBD_VIN_LENGTH + 1]);

// Servicios de DTC (todos de lectura; ver docs/seguridad.md).
#define OBD_SERVICE_STORED_DTCS 0x03
#define OBD_SERVICE_PENDING_DTCS 0x07
#define OBD_SERVICE_PERMANENT_DTCS 0x0A

// Decodifica DTC de los servicios 03, 07 y 0A (respuestas 43, 47 y 4A) de una ECU, sin
// envoltura de transporte:
// - Línea K / J1850: mensajes de 7 bytes (SID + 3 pares, relleno 00 00); con más de 3 DTC
//   llegan varios, concatenados.
// - CAN (ISO 15765-4): SID + número de DTC + pares, ya ensamblado si es multimarco.
// 14 bytes que encajan en ambos formatos se rechazan como ambiguos.
// Cada DTC se formatea como "P0118" (6 bytes con '\0'). Devuelve el total de DTC
// (aunque supere max_dtcs; solo se escriben max_dtcs), o -1 si la respuesta es inválida.
int obd_decode_dtcs(const uint8_t *response, size_t length, char out_dtcs[][6], size_t max_dtcs);

// Simula la respuesta de línea K (7 bytes) de un servicio de DTC según el paso:
// 03 con 0, 1 y 3 DTC a lo largo del ciclo de 20 pasos, 07 con un pendiente antes
// de confirmarse y 0A sin DTC. Devuelve 0 para otros servicios o si no cabe.
size_t obd_simulate_dtc_service(unsigned step, uint8_t service, uint8_t *response,
                                size_t max_length);

// Equivale a obd_simulate_dtc_service(step, 0x03, ...).
size_t obd_simulate_dtcs(unsigned step, uint8_t *response, size_t max_length);

#endif
