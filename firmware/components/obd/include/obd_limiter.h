#ifndef DRIVECORE_OBD_LIMITER_H
#define DRIVECORE_OBD_LIMITER_H

// Limitador de cadencia: envuelve un obd_transport_t y espera lo necesario para que
// entre solicitudes al vehículo haya al menos min_interval_ms (P3min en KWP2000,
// ≥ 55 ms) y no más de max_per_second en cualquier ventana de 1 s. Todo lo que llega
// al vehículo (telemetría, DTC, VIN) debe pasar por él; ver docs/seguridad.md.

#include "obd.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define OBD_LIMITER_MAX_RATE 20
#define OBD_LIMITER_DEFAULT_MIN_INTERVAL_MS 60
#define OBD_LIMITER_DEFAULT_MAX_PER_SECOND 10

typedef struct {
    uint32_t (*now_ms)(void *context);            // reloj monótono
    // Espera bloqueante; false si se canceló (p. ej. Ctrl+C) y no hay que seguir.
    bool (*sleep_ms)(void *context, uint32_t ms);
    void *context;
} obd_clock_t;

typedef struct {
    obd_transport_t inner;
    obd_clock_t clock;
    uint32_t min_interval_ms;
    unsigned max_per_second; // 0 = sin máximo
    bool has_last;
    uint32_t last_end_ms;                 // fin de la última respuesta
    uint32_t starts[OBD_LIMITER_MAX_RATE]; // inicios recientes (anillo)
    size_t start_count;
    size_t next_start;
    bool cancelled; // la última solicitud no se envió porque se canceló la espera
} obd_limiter_t;

// max_per_second no puede superar OBD_LIMITER_MAX_RATE.
bool obd_limiter_init(obd_limiter_t *limiter, obd_transport_t inner, obd_clock_t clock,
                      uint32_t min_interval_ms, unsigned max_per_second);

// Milisegundos que hay que esperar en now_ms antes de la siguiente solicitud.
uint32_t obd_limiter_wait_ms(const obd_limiter_t *limiter, uint32_t now_ms);

// Implementación de obd_transport_t.request; el contexto es el obd_limiter_t.
size_t obd_limiter_request(void *context, uint8_t service, const uint8_t *data, size_t data_len,
                           uint8_t *response, size_t capacity);

// Implementación de obd_transport_t.request_all; el contexto es el obd_limiter_t.
size_t obd_limiter_request_all(void *context, uint8_t service, const uint8_t *data,
                               size_t data_len, uint8_t *buffer, size_t capacity,
                               obd_reply_t *replies, size_t max_replies);

// Transporte limitado, para usar con obd_request() y obd_request_all().
obd_transport_t obd_limiter_transport(obd_limiter_t *limiter);

#endif
