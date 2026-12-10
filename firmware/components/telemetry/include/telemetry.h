#ifndef DRIVECORE_TELEMETRY_H
#define DRIVECORE_TELEMETRY_H

#include "dtc_monitor.h"
#include "gnss.h"
#include "obd.h"
#include "obd_pids.h"

typedef struct {
    unsigned sequence;
    double rpm;
    double speed_kmh;
    double coolant_c;
    // Voltaje en el conector (ATRV, parámetro vehicle.battery_voltage). Opcional: lo
    // completa quien tenga acceso al adaptador; telemetry_collect lo deja ausente.
    bool has_battery_v;
    double battery_v;
    // El vehículo no informa la velocidad o la temperatura: quedan en cero y la muestra no
    // se puede serializar (telemetry-v1 y v2 las exigen).
    bool partial;
} telemetry_sample_t;

// Lecturas del ciclo actual, indexadas por las definiciones de vehicle-db.
typedef struct {
    bool present[OBD_PARAM_COUNT];
    double values[OBD_PARAM_COUNT];
} telemetry_values_t;

// Lee RPM, velocidad y temperatura; estas dos, solo si el vehículo las soporta (pids NULL o
// desconocido = se piden). Solo modifica sample si todas las lecturas son válidas (y entonces
// deja el voltaje ausente).
bool telemetry_collect(const obd_transport_t *transport, const obd_pids_t *pids,
                       unsigned sequence, telemetry_sample_t *sample);

// Cada cuántas muestras se relee el refrigerante, que cambia despacio.
#define TELEMETRY_COOLANT_EVERY 5

// Turno de los PID del catálogo que no van en todas las muestras. Se inicia en cero, y de
// nuevo en cada conexión: los valores son de un vehículo.
typedef struct {
    unsigned turn;   // muestras leídas
    unsigned next;   // desde qué PID buscar el siguiente (hasta 0x100, uno más que el último)
    unsigned cycles; // vueltas completas
    bool valid[OBD_PARAM_COUNT]; // falso si nunca se leyó o falló la última vez
    double values[OBD_PARAM_COUNT];
} telemetry_rotation_t;

// Como telemetry_collect y con las mismas solicitudes por muestra (en KWP2000 cada una tarda
// ~0,33 s): RPM, velocidad y una tercera, que es el refrigerante cada TELEMETRY_COOLANT_EVERY
// muestras y, si no, el siguiente PID soportado del catálogo. Si ese calla, la muestra sale
// igual. Sin lista de PIDs o sin rotation, la tercera es siempre el refrigerante.
bool telemetry_collect_rotating(const obd_transport_t *transport, const obd_pids_t *pids,
                                telemetry_rotation_t *rotation, unsigned sequence,
                                telemetry_sample_t *sample);

// Con values, conserva las lecturas del ciclo incluso si otro PID falló. sample mantiene
// el refrigerante en caché para la pantalla; solo values se usa para los PIDs de v3.
bool telemetry_collect_cycle(const obd_transport_t *transport, const obd_pids_t *pids,
                             telemetry_rotation_t *rotation, unsigned sequence,
                             telemetry_sample_t *sample, telemetry_values_t *values);

// Obtiene una muestra simulada decodificada a partir del paso indicado.
bool telemetry_collect_simulated(unsigned step, telemetry_sample_t *sample);

// Serializa una muestra simulada según el contrato telemetry-v1, sin salto de línea. -1 si
// está incompleta.
int telemetry_format_json(const telemetry_sample_t *sample, char *buffer, size_t size);

// Serializa una muestra según telemetry-v2, sin salto de línea. source es "simulated"
// u "obd2"; gnss NULL equivale a {"valid":false}. dtcs apunta al primero de dtc_count
// códigos de un arreglo char [n][6] (p. ej. dtc_list_t.codes[0]): los almacenados (03).
// Devuelve la longitud completa como snprintf (el buffer puede ser NULL con size 0),
// o -1 si los argumentos no cumplen el contrato.
int telemetry_format_json_v2(const telemetry_sample_t *sample, const char *source,
                             const gnss_fix_t *gnss, const char *dtcs, size_t dtc_count,
                             char *buffer, size_t size);

// Muestra simulada v2 del paso step: transporte OBD, GNSS y DTC simulados, con el
// mismo camino que el vehículo real (obd_request, política y dtc_monitor). monitor
// conserva los DTC entre pasos y now_ms decide cuándo se releen. sample y fix son
// opcionales y reciben lo generado (para la OLED y las alertas).
bool telemetry_simulate_v2(unsigned step, uint32_t now_ms, dtc_monitor_t *monitor,
                           telemetry_sample_t *sample, gnss_fix_t *fix, char *buffer,
                           size_t size);

// Genera y serializa una muestra simulada. Devuelve false si no cabe en buffer.
bool telemetry_format_simulated(unsigned step, char *buffer, size_t size);

#endif
