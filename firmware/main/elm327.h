#ifndef DRIVECORE_ELM327_H
#define DRIVECORE_ELM327_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    ELM327_OK = 0,
    ELM327_ERR_EMPTY,
    ELM327_ERR_NO_DATA,
    ELM327_ERR_STOPPED,
    ELM327_ERR_UNABLE_TO_CONNECT,
    ELM327_ERR_BUS_ERROR,
    ELM327_ERR_UNKNOWN_CMD,
    ELM327_ERR_FORMAT,
    ELM327_ERR_OVERFLOW
} elm327_status_t;

// Secuencia estándar de inicialización AT para adaptadores ELM327 / Vgate iCar Pro.
extern const char *const ELM327_INIT_COMMANDS[];
extern const size_t ELM327_INIT_COMMAND_COUNT;

typedef struct {
    // Envía command (ya terminado en CR) y lee hasta '>' inclusive.
    // La respuesta debe terminar en NUL. Devuelve false ante error, timeout o truncamiento.
    bool (*exchange)(void *context, const char *command, char *response, size_t capacity);
    void *context;
} elm327_link_t;

// Protocolos OBD del ELM327, con la numeración de ATSPn / ATDPN.
typedef enum {
    ELM327_PROTOCOL_UNKNOWN = 0, // aún no detectado (ATDPN "A0") o respuesta inválida
    ELM327_PROTOCOL_J1850_PWM,
    ELM327_PROTOCOL_J1850_VPW,
    ELM327_PROTOCOL_ISO9141_2,
    ELM327_PROTOCOL_ISO14230_4_KWP_5BAUD,
    ELM327_PROTOCOL_ISO14230_4_KWP_FAST,
    ELM327_PROTOCOL_ISO15765_4_CAN_11_500,
    ELM327_PROTOCOL_ISO15765_4_CAN_29_500,
    ELM327_PROTOCOL_ISO15765_4_CAN_11_250,
    ELM327_PROTOCOL_ISO15765_4_CAN_29_250,
    ELM327_PROTOCOL_SAE_J1939,
    ELM327_PROTOCOL_USER1_CAN,
    ELM327_PROTOCOL_USER2_CAN
} elm327_protocol_t;

// Interpreta la respuesta a ATDPN ("A5", "6", ...).
elm327_protocol_t elm327_parse_protocol(const char *raw);

// Envía ATDPN. Llamar después de la primera respuesta OBD: con ATSP0 el protocolo se
// detecta en esa solicitud. Devuelve false si aún no hay protocolo.
bool elm327_detect_protocol(const elm327_link_t *link, elm327_protocol_t *protocol);

// Identificador estable para contratos ("iso14230-4-kwp-fast"); NULL si es desconocido.
const char *elm327_protocol_id(elm327_protocol_t protocol);

// Etiqueta de hasta 5 caracteres para la OLED ("KWPF"); "?" si es desconocido.
const char *elm327_protocol_label(elm327_protocol_t protocol);

// Configura una conexión ELM327 abierta, desactivando el eco y las cabeceras.
bool elm327_initialize(const elm327_link_t *link);

// Implementación de obd_transport_t.request. El contexto apunta a un elm327_link_t
// inicializado. Arma el comando hex con el servicio y los datos; también consulta la
// política, por si alguien llama al transporte sin pasar por obd_request().
size_t elm327_request(void *context, uint8_t service, const uint8_t *data, size_t data_len,
                      uint8_t *response, size_t capacity);

// Extrae el payload OBD-II de una respuesta ASCII sin eco del comando.
// Admite espacios, separadores CR/LF y el prompt '>'.
elm327_status_t elm327_parse_hex_response(const char *raw,
                                          uint8_t *out_bytes,
                                          size_t max_bytes,
                                          size_t *out_len);

// Verifica si una respuesta a un comando AT de configuración contiene "OK".
bool elm327_is_ok_response(const char *raw);

#endif
