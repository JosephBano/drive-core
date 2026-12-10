#ifndef DRIVECORE_ELM327_SESSION_H
#define DRIVECORE_ELM327_SESSION_H

// Sesión con el adaptador ELM327: conecta (reinicio y protocolo), detecta la pérdida
// de conexión y reintenta con espera creciente sin tocar el enlace mientras espera.

#include "elm327.h"
#include "obd.h"

#include <stdbool.h>
#include <stdint.h>

#define ELM327_SESSION_BACKOFF_BASE_MS 1000
#define ELM327_SESSION_BACKOFF_MAX_MS 60000

typedef struct {
    elm327_link_t *link;
    elm327_protocol_t preferred; // aprendido; UNKNOWN = búsqueda automática (ATSP0)
    uint32_t backoff_base_ms;
    uint32_t backoff_max_ms;
    bool connected;
    unsigned failures;    // fallos de conexión seguidos desde la última muestra correcta
    uint32_t retry_at_ms; // no se toca el enlace antes de esta hora
    bool identified;
    elm327_protocol_t protocol;   // detectado con ATDPN
    char vin[OBD_VIN_LENGTH + 1]; // "" si el vehículo no lo informa
} elm327_session_t;

void elm327_session_init(elm327_session_t *session, elm327_link_t *link,
                         elm327_protocol_t preferred, uint32_t backoff_base_ms,
                         uint32_t backoff_max_ms);

// Espera tras el fallo actual: base · 2^(fallos-1), con tope en backoff_max_ms.
uint32_t elm327_session_backoff_ms(const elm327_session_t *session);

// Devuelve true si la sesión está conectada. Si no lo está y ya es la hora, reinicia
// el adaptador y elige el protocolo; si falla, programa el siguiente intento.
bool elm327_session_ensure(elm327_session_t *session, uint32_t now_ms);

// La última solicitud falló porque el enlace cayó o el bus no responde (UNABLE TO CONNECT,
// BUS ERROR), no por un NO DATA o una respuesta inválida.
bool elm327_session_lost(const elm327_session_t *session);

// Informa el resultado de una muestra. Una muestra correcta reinicia la espera. Si falló
// por elm327_session_lost, la sesión se desconecta; un NO DATA en un PID no cuenta.
void elm327_session_report(elm327_session_t *session, bool sample_ok, uint32_t now_ms);

// Reposo: suelta la sesión sin contar un fallo. Al despertar se reinicia el adaptador y
// se vuelve a identificar el vehículo, sin espera.
void elm327_session_suspend(elm327_session_t *session);

// Tras la primera muestra correcta: protocolo (ATDPN) y VIN (09 02). El protocolo
// detectado pasa a ser el preferido. Devuelve true solo la vez que identifica.
bool elm327_session_identify(elm327_session_t *session, const obd_transport_t *transport);

#endif
