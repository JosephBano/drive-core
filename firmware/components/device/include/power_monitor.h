#ifndef DRIVECORE_POWER_MONITOR_H
#define DRIVECORE_POWER_MONITOR_H

// Reposo con motor apagado (docs/seguridad.md): consultar un vehículo apagado puede
// mantener despiertos sus módulos y descargar la batería.
//
//   ACTIVO ──indicio de apagado──▶ SOSPECHA ──N ms + indicio firme──▶ REPOSO
//     ▲                               │                          │
//     └─────────────── desaparece ────┘                          │
//     └── voltaje de carga o subida brusca, RPM > 0 en un sondeo o movimiento GNSS ─┘
//
// Indicio de apagado: el OBD calla o responde RPM = 0, y además el voltaje está por debajo
// de off_voltage_v. Para dormir, el indicio debe durar N ms desde que empezó y, si es
// silencio, sumar M muestras seguidas sin respuesta. El voltaje solo no basta: con el
// motor en ralentí y cargas encendidas puede bajar de 12 V. Si el adaptador no informa el
// voltaje, cuenta solo el indicio OBD.
//
// Para despertar no basta un umbral absoluto: con la batería baja y cargas encendidas, el
// alternador del Aveo en ralentí no pasó de 12,6 V. Despierta también una subida de
// wake_rise_v sobre el mínimo de las últimas POWER_RISE_WINDOW lecturas (el arranque sube
// ~1 V en 20 s; la recuperación de la batería es mucho más lenta).
//
// En REPOSO no hay muestras OBD. Se sondea el voltaje (medido por el adaptador, sin
// tráfico en el bus) y, solo si el adaptador no lo informa, el OBD muy espaciado. Si el
// voltaje vuelve a leerse tras un corte del enlace, se hace una sola solicitud de RPM: el
// motor pudo arrancar sin que se viera la subida de voltaje. Mientras el voltaje no responde
// (adaptador ausente o Bluetooth caído), su periodo se duplica hasta voltage_probe_max_ms:
// cada intento abre la conexión, que puede bloquear varios segundos y gasta batería.

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    POWER_ACTIVE,
    POWER_SUSPECT_OFF,
    POWER_SLEEP,
} power_state_t;

typedef enum {
    POWER_ACTION_SAMPLE,        // tomar una muestra OBD normal
    POWER_ACTION_PROBE_VOLTAGE, // reposo: leer el voltaje
    POWER_ACTION_PROBE_OBD,     // reposo: una solicitud OBD (RPM), sin voltaje o tras un corte
    POWER_ACTION_WAIT,          // reposo: nada que hacer ahora
} power_action_t;

typedef struct {
    unsigned silent_samples;  // M: muestras seguidas sin respuesta = el OBD calla
    uint32_t confirm_ms;      // N: el indicio debe durar esto para entrar en reposo
    double off_voltage_v;     // por debajo: el alternador no carga
    double wake_voltage_v;    // por encima: el alternador carga (motor en marcha)
    double wake_rise_v;       // o una subida así sobre el mínimo de las últimas lecturas
    uint32_t voltage_probe_ms; // periodo de sondeo de voltaje en reposo; 0 = sin sondeo
    uint32_t voltage_probe_max_ms; // tope de ese periodo si el voltaje no responde; 0 = sin
                                   // espera creciente
    uint32_t obd_probe_ms;    // periodo del sondeo OBD en reposo sin voltaje; 0 = sin sondeo
                              // periódico (la comprobación tras un corte se hace igual)
    double wake_speed_kmh;    // velocidad GNSS que despierta
} power_config_t;

#define POWER_CONFIG_DEFAULT                                                                  \
    {                                                                                         \
        .silent_samples = 5, .confirm_ms = 30000, .off_voltage_v = 13.0,                      \
        .wake_voltage_v = 13.2, .wake_rise_v = 0.4, .voltage_probe_ms = 10000,            \
        .voltage_probe_max_ms = 30000, .obd_probe_ms = 300000,                                \
        .wake_speed_kmh = 10.0                                                                \
    }

// Resultado de una muestra, un sondeo o una lectura GNSS. Los campos ausentes no cuentan.
typedef struct {
    bool obd_tried; // hubo una solicitud OBD (implícito si obd_ok)
    bool obd_ok;    // el vehículo respondió (rpm válido)
    double rpm;
    bool voltage_tried; // hubo una lectura de voltaje, con o sin respuesta
    bool has_voltage;
    double voltage_v;
    bool has_speed;
    double speed_kmh;
} power_input_t;

// Lecturas de voltaje en reposo con las que se compara la subida (3 × 10 s = 30 s).
#define POWER_RISE_WINDOW 3

typedef struct {
    power_config_t config;
    power_state_t state;
    unsigned silent_count;
    uint32_t suspect_since_ms;
    bool off_confirmed;         // el indicio basta para dormir (M silencios o RPM = 0)
    bool voltage_seen;          // la última lectura de voltaje intentada tuvo respuesta
    bool recheck_engine;        // reposo: el voltaje volvió tras un corte, consultar RPM
    unsigned voltage_misses;    // reposo: lecturas de voltaje seguidas sin respuesta
    uint32_t next_voltage_probe_ms;
    uint32_t next_obd_probe_ms;
    double last_voltage_v;      // última lectura válida desde que despertó
    bool has_last_voltage;
    double window_v[POWER_RISE_WINDOW]; // reposo: lecturas recientes, la más nueva al final
    unsigned window_count;
} power_monitor_t;

// Devuelve false si la configuración no es válida (M = 0 o sin histéresis).
bool power_monitor_init(power_monitor_t *monitor, const power_config_t *config);

// Qué hacer ahora. En reposo, al devolver un sondeo lo da por programado.
power_action_t power_monitor_next(power_monitor_t *monitor, uint32_t now_ms);

// Aplica el resultado de una muestra o sondeo (input NULL = solo avanza el tiempo) y
// devuelve el estado resultante.
power_state_t power_monitor_update(power_monitor_t *monitor, const power_input_t *input,
                                   uint32_t now_ms);

const char *power_state_name(power_state_t state);

#endif
