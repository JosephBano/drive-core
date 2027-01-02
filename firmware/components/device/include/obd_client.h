#ifndef DRIVECORE_OBD_CLIENT_H
#define DRIVECORE_OBD_CLIENT_H

// Cliente OBD-II: el mismo ciclo en la herramienta de Linux
// (RFCOMM), el puente de banco y el firmware. Une la sesión con reconexión, el limitador,
// la política de servicios, la lectura de DTC y el reposo con motor apagado.
//
// Cada llamada a obd_client_step hace lo que pide el monitor de reposo (muestra, sondeo o
// nada) y devuelve cuánto esperar hasta la siguiente. El cliente guarda punteros a sus
// propios campos: no se copia ni se mueve después de obd_client_init.

#include "dtc_monitor.h"
#include "obd_j1979_2.h"
#include "obd_limiter.h"
#include "obd_pids.h"
#include "power_monitor.h"
#include "protocol_memory.h"
#include "telemetry_v3.h"
#include "vehicle_adapter.h"

#include <stdbool.h>
#include <stdint.h>

#define OBD_CLIENT_DTC_RETRY_MS 5000
// Espera entre ciclos en reposo o sin conexión (el monitor decide si hay algo que hacer).
#define OBD_CLIENT_IDLE_MS 200

typedef struct {
    // Una línea de registro, sin salto de línea. Obligatorio.
    void (*log)(void *context, const char *text);
    // Una línea telemetry-v2, sin salto de línea. Obligatorio.
    void (*emit)(void *context, const char *json);
    // Opcional: el protocolo aprendido cambió (la memoria contiene el VIN: dato personal).
    void (*save_protocols)(void *context, const protocol_memory_t *memory);
    void *context;
} obd_client_io_t;

typedef struct {
    uint32_t sample_interval_ms;
    uint32_t dtc_interval_ms;
    bool verbose; // registra también los sondeos de reposo
} obd_client_config_t;

typedef struct {
    const char *device_id;
    const char *firmware;
    uint64_t boot_id;
    void (*emit)(void *context, const char *trip_id, bool session, const char *json);
    char *buffer;
    size_t size; // al menos TELEMETRY_V3_JSON_MAX
} obd_client_v3_t;

typedef struct {
    obd_client_config_t config;
    obd_client_io_t io;
    obd_clock_t clock;
    vehicle_adapter_t adapter;
    bool connected;
    bool identified;
    vehicle_identity_t identity; // protocolo y VIN detectados en la conexión actual
    obd_limiter_t limiter;
    obd_transport_t transport; // limitado: todo lo que va al vehículo pasa por aquí
    obd_j1979_2_t j1979_2;
    obd_transport_t uds_transport; // lo mismo, sobre transport, para vehículos con J1979-2
    bool uses_uds;             // el último vehículo que informó sus PID usa J1979-2
    obd_pids_t pids;           // soportados; se descubren al conectar
    bool pids_retried;         // ya se reconectó una vez por una lista incompleta
    bool pids_settled;         // ya no hace falta preguntar por ellos en esta conexión
    telemetry_rotation_t rotation; // los PID que no van en todas las muestras
    bool logged_rotation;      // ya se registró su primera vuelta
    bool warned_partial;       // ya se avisó que faltan datos para telemetry-v2
    dtc_monitor_t dtc;
    power_monitor_t power;
    power_state_t power_state; // último estado registrado
    protocol_memory_t memory;
    unsigned sequence; // muestras emitidas
    telemetry_sample_t last_sample; // la última emitida (para la pantalla y las alertas)
    gnss_fix_t last_fix; // posición incluida en la última muestra
    bool (*read_gnss)(void *context, gnss_fix_t *fix); // NULL = sin receptor
    void *gnss_context;
    uint32_t connected_at_ms;
    const obd_client_v3_t *v3;
    uint64_t uptime_ms;
    uint32_t uptime_clock;
    uint32_t trip_number;
    char trip_id[TELEMETRY_TRIP_ID_MAX + 1]; // vacío hasta emitir la cabecera
    char line[512]; // fuera de la pila: en el ESP8266 el lazo tiene 4 KB
} obd_client_t;

// memory puede ser NULL (sin protocolos aprendidos). Devuelve false si falta algo.
bool obd_client_init(obd_client_t *client, const obd_client_config_t *config,
                     vehicle_adapter_t adapter, obd_clock_t clock, obd_client_io_t io,
                     const protocol_memory_t *memory);

// Opcional, después de init y antes del primer step. La configuración y su búfer
// deben vivir hasta que deje de usarse el cliente.
bool obd_client_enable_v3(obd_client_t *client, const obd_client_v3_t *config);

// Opcional, después de init: receptor GNSS. read se llama en cada muestra, no debe bloquear y
// devuelve false si no hay una posición reciente. Con el vehículo simulado no se usa: la
// posición también es simulada.
void obd_client_set_gnss(obd_client_t *client, bool (*read)(void *context, gnss_fix_t *fix),
                         void *context);

// Viaje v3 en curso o, si aún no empieza, el que emitirá la siguiente sesión. Devuelve
// false, sin tocar id, en v2.
bool obd_client_trip_id(const obd_client_t *client, char id[TELEMETRY_TRIP_ID_MAX + 1]);

// Un ciclo. Devuelve los ms que conviene esperar antes del siguiente. *emitted (opcional)
// indica si salió una línea de telemetría.
uint32_t obd_client_step(obd_client_t *client, bool *emitted);

#endif
