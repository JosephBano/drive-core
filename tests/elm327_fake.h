#ifndef DRIVECORE_TESTS_ELM327_FAKE_H
#define DRIVECORE_TESTS_ELM327_FAKE_H

// ELM327 simulado para las pruebas: responde como el V-LINK con el Aveo (KWP rápido, sin
// espacios y con cabeceras). Cuenta las solicitudes que llegarían al bus del vehículo.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ELM327_FAKE_VIN "1DRVC0RE000000001" // ficticio, válido según ISO 3779

typedef struct {
    bool adapter_on; // false: el adaptador no contesta (enlace caído)
    bool ecu_on;     // false: llave quitada, el bus no responde (NO DATA)
    double rpm;
    double speed_kmh;
    double coolant_c;
    double voltage_v;
    bool has_voltage; // false: ATRV responde "?"
    bool bus_error;   // true: las solicitudes OBD responden "BUS ERROR" (ATRV sigue)
    const char *masks[2];  // respuesta a 01 00 y 01 20 (NULL = NO DATA)
    unsigned bus_requests; // solicitudes OBD (las que ve el vehículo)
    unsigned pid_requests[256]; // de ellas, las del servicio 01, por PID
    unsigned resets;       // ATZ recibidos
    unsigned voltage_reads;
    bool j1979_2;          // vehículo nuevo en CAN: solo responde a 22 F4xx y 19 42/55
    unsigned uds_pending;  // las próximas respuestas UDS llegan tras este número de 7F xx 78
    bool headers;          // ATH1 recibido desde el último reinicio
    const char *fail_cmd;  // comando que falla (NULL = ninguno)...
    unsigned fail_times;   // ...cuántas veces más
    bool fail_with_bus_error; // responde BUS ERROR; si no, el adaptador se reinicia y calla
    bool bare_cr_seen;     // se envió un comando vacío o un CR suelto
    const char *name;      // respuesta a ATI (NULL = "ELM327 v1.5")
} elm327_fake_t;

void elm327_fake_init(elm327_fake_t *fake);

// Respuesta al comando (terminado en CR), con el prompt. false = el adaptador no contesta.
bool elm327_fake_reply(elm327_fake_t *fake, const char *command, char *response,
                       size_t capacity);

#endif
