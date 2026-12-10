#ifndef DRIVECORE_ELM327_H
#define DRIVECORE_ELM327_H

#include "obd.h"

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
    ELM327_ERR_OVERFLOW,
    ELM327_ERR_LINK // el adaptador no respondió (enlace caído o tiempo de espera agotado)
} elm327_status_t;

// Tiempos de espera del enlace hasta el prompt '>', según el comando.
#define ELM327_TIMEOUT_RESET_MS 5000   // ATZ: el adaptador se reinicia
#define ELM327_TIMEOUT_AT_MS 2000      // ajustes y consultas locales del adaptador
#define ELM327_TIMEOUT_OBD_MS 5000     // solicitud OBD con el protocolo ya establecido
#define ELM327_TIMEOUT_SEARCH_MS 20000 // primera solicitud tras elegir protocolo (búsqueda e init)
#define ELM327_RESET_ATTEMPTS 3

// Secuencia de inicialización AT (sin protocolo: ver elm327_select_protocol).
extern const char *const ELM327_INIT_COMMANDS[];
extern const size_t ELM327_INIT_COMMAND_COUNT;

// Respuesta más larga que se admite, con cabeceras: unos 100 bytes de DTC de dos ECU.
#define ELM327_RESPONSE_SIZE 384

typedef struct {
    // Envía command (ya terminado en CR) y lee hasta '>' inclusive, como mucho timeout_ms.
    // La respuesta debe terminar en NUL. Devuelve false ante error, timeout o truncamiento.
    bool (*exchange)(void *context, const char *command, char *response, size_t capacity,
                     uint32_t timeout_ms);
    void *context;
    // Estado que mantiene este módulo (inicializar a cero).
    bool searching;              // la próxima solicitud OBD puede tardar ELM327_TIMEOUT_SEARCH_MS
    bool link_failed;            // algún intercambio quedó sin respuesta: hay que reiniciar el
                                 // adaptador, que pudo perder sus ajustes (elm327_initialize)
    elm327_status_t last_status; // resultado de la última solicitud OBD
    char raw[ELM327_RESPONSE_SIZE]; // su respuesta; fuera de la pila (4 KB en el ESP8266)
} elm327_link_t;

// Enlace con el estado en cero: elm327_link_t link = ELM327_LINK(exchange, context);
#define ELM327_LINK(exchange_fn, ctx) {.exchange = (exchange_fn), .context = (ctx)}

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
bool elm327_detect_protocol(elm327_link_t *link, elm327_protocol_t *protocol);

// Elige el protocolo: UNKNOWN → ATSP0 (búsqueda automática); si no, ATSPAn (prueba n y,
// si falla, busca) o, con force, ATSPn (solo n). La siguiente solicitud OBD usa
// ELM327_TIMEOUT_SEARCH_MS.
bool elm327_select_protocol(elm327_link_t *link, elm327_protocol_t protocol, bool force);

// Protocolo a partir de su identificador estable; UNKNOWN si no existe.
elm327_protocol_t elm327_protocol_from_id(const char *id);

// Lee el voltaje en el pin 16 del conector (ATRV). No transmite nada al bus del vehículo.
bool elm327_read_voltage(elm327_link_t *link, double *volts);

// Identificador estable para contratos ("iso14230-4-kwp-fast"); NULL si es desconocido.
const char *elm327_protocol_id(elm327_protocol_t protocol);

// Etiqueta de hasta 5 caracteres para la OLED ("KWPF"); "?" si es desconocido.
const char *elm327_protocol_label(elm327_protocol_t protocol);

// Reinicia el adaptador (ATZ, hasta ELM327_RESET_ATTEMPTS intentos: recién encendido
// puede responder "?"), desactiva eco, saltos de línea y espacios, y activa las cabeceras.
bool elm327_initialize(elm327_link_t *link);

// Implementación de obd_transport_t.request. El contexto apunta a un elm327_link_t
// inicializado. Arma el comando hex con el servicio y los datos; también consulta la
// política, por si alguien llama al transporte sin pasar por obd_request(). Si responden
// varias ECU se queda con la primera respuesta positiva, en orden de dirección (el motor).
size_t elm327_request(void *context, uint8_t service, const uint8_t *data, size_t data_len,
                      uint8_t *response, size_t capacity);

// Implementación de obd_transport_t.request_all, con el mismo contexto.
size_t elm327_request_all(void *context, uint8_t service, const uint8_t *data, size_t data_len,
                          uint8_t *buffer, size_t capacity, obd_reply_t *replies,
                          size_t max_replies);

// Transporte OBD sobre el enlace.
obd_transport_t elm327_transport(elm327_link_t *link);

// Verifica si una respuesta a un comando AT de configuración contiene "OK".
bool elm327_is_ok_response(const char *raw);

// Un comando que se puede enviar: empieza por un carácter visible (no vacío, ni un CR
// suelto, ni solo espacios). Lo demás el ELM327 lo toma como línea vacía y repite el
// último comando, que pudo enviar otra aplicación sin pasar por la política de servicios.
bool elm327_command_sendable(const char *command);

#endif
