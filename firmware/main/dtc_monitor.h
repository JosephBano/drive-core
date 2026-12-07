#ifndef DRIVECORE_DTC_MONITOR_H
#define DRIVECORE_DTC_MONITOR_H

// Lectura periódica de DTC (servicios 03, 07 y 0A): al iniciar y luego con una
// cadencia baja, nunca en cada muestra. Conserva el último valor válido si una
// lectura falla.

#include "obd.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DTC_MONITOR_MAX_CODES 16

typedef enum {
    DTC_LIST_UNKNOWN = 0, // aún no hay una lectura válida
    DTC_LIST_OK,          // última lectura válida en codes
    DTC_LIST_UNSUPPORTED  // el vehículo respondió que no implementa el servicio
} dtc_list_state_t;

typedef struct {
    dtc_list_state_t state;
    size_t count; // códigos guardados en codes (como máximo DTC_MONITOR_MAX_CODES)
    size_t total; // códigos que informó el vehículo (puede superar count)
    char codes[DTC_MONITOR_MAX_CODES][6];
} dtc_list_t;

typedef struct {
    uint32_t interval_ms; // entre lecturas correctas del servicio 03
    uint32_t retry_ms;    // tras fallar la lectura del servicio 03
    uint32_t next_due_ms;
    bool started;
    dtc_list_t stored;    // 03: los que van en telemetry-v2 "dtcs"
    dtc_list_t pending;   // 07
    dtc_list_t permanent; // 0A
} dtc_monitor_t;

void dtc_monitor_init(dtc_monitor_t *monitor, uint32_t interval_ms, uint32_t retry_ms);

// Lee 03, 07 y 0A si toca (la primera llamada siempre lee). now_ms es un reloj
// monótono en milisegundos; se admite que dé la vuelta. Devuelve true si consultó
// al vehículo, aunque alguna lectura haya fallado.
bool dtc_monitor_poll(dtc_monitor_t *monitor, const obd_transport_t *transport, uint32_t now_ms);

#endif
