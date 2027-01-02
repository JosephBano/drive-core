#ifndef DRIVECORE_ELM327_STREAM_H
#define DRIVECORE_ELM327_STREAM_H

// Intercambio con el ELM327 sobre un flujo de bytes (Bluetooth SPP en el ESP32, el puente
// USB del banco): implementa elm327_link_t.exchange. Conecta si hace falta, descarta lo
// pendiente sin transmitir nada, envía el comando y lee hasta el prompt '>'.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ELM327_STREAM_TIMEOUT (-1) // read: no llegó nada a tiempo
#define ELM327_STREAM_LOST (-2)    // read: el enlace se cayó

typedef struct {
    // true si hay conexión; si no la hay, intenta abrirla (puede tardar unos segundos).
    bool (*connect)(void *context);
    bool (*write)(void *context, const uint8_t *data, size_t length);
    // Un byte (0..255), ELM327_STREAM_TIMEOUT o ELM327_STREAM_LOST. timeout_ms 0 = no espera.
    int (*read)(void *context, uint32_t timeout_ms);
    uint32_t (*now_ms)(void *context);
    void *context;
} elm327_stream_t;

// context apunta a un elm327_stream_t. Devuelve false si no hay conexión, se cayó, se
// agotó el tiempo o la respuesta no cabe (capacity incluye el NUL). Un "respuesta pendiente"
// del vehículo prorroga el plazo (elm327_reply_pending).
bool elm327_stream_exchange(void *context, const char *command, char *response,
                            size_t capacity, uint32_t timeout_ms);

#endif
