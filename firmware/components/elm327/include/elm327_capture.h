#ifndef DRIVECORE_ELM327_CAPTURE_H
#define DRIVECORE_ELM327_CAPTURE_H

// Captura de intercambios crudos con el ELM327: envuelve elm327_link_t.exchange y entrega
// una línea JSON por comando. Solo observa: no envía nada ni cambia el resultado.
//
//   {"uptime_ms":1000,"latency_ms":330,"tx":"010C","rx":"84F111410C0C961E\r\r>","status":"ok"}
//
// Contiene el VIN si se consultó (dato personal).

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Cabe ELM327_RESPONSE_SIZE con todos los bytes escapados.
#define ELM327_CAPTURE_LINE_MAX 2560

typedef struct {
    // Intercambio real (p. ej. elm327_stream_exchange) y su contexto.
    bool (*exchange)(void *context, const char *command, char *response, size_t capacity,
                     uint32_t timeout_ms);
    void *exchange_context;
    uint32_t (*now_ms)(void *context);
    void *clock_context;
    // Una línea, con su salto de línea. Vale solo durante la llamada.
    void (*emit)(void *context, const char *line, size_t length);
    void *emit_context;
} elm327_capture_io_t;

typedef struct {
    elm327_capture_io_t io;
    bool enabled;       // se puede cambiar en cualquier momento
    uint64_t uptime_ms; // now_ms sin la vuelta de los 32 bits
    uint32_t last_ms;
    char line[ELM327_CAPTURE_LINE_MAX]; // fuera de la pila
} elm327_capture_t;

// Queda desactivada. Devuelve false si falta alguna función.
bool elm327_capture_init(elm327_capture_t *capture, const elm327_capture_io_t *io);

// Implementa elm327_link_t.exchange; context apunta a un elm327_capture_t.
bool elm327_capture_exchange(void *context, const char *command, char *response,
                             size_t capacity, uint32_t timeout_ms);

#endif
