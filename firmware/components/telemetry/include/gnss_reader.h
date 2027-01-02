#ifndef DRIVECORE_GNSS_READER_H
#define DRIVECORE_GNSS_READER_H

// Arma las sentencias NMEA que llegan por el UART en trozos de cualquier tamaño y recuerda la
// última posición mientras sea reciente. No bloquea ni usa memoria dinámica.

#include "gnss.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// NMEA 0183 admite 82 caracteres con CR y LF; algunos receptores se pasan un poco.
#define GNSS_LINE_MAX 120

typedef enum {
    GNSS_NO_DATA, // ninguna sentencia válida reciente: sin módulo, sin RX o a otra velocidad
    GNSS_NO_FIX,  // llegan sentencias, pero sin una posición reciente
    GNSS_FIX
} gnss_state_t;

typedef struct {
    uint32_t max_age_ms;
    char line[GNSS_LINE_MAX + 1];
    size_t length; // 0 = esperando '$'
    bool has_data;
    uint32_t data_at_ms; // última sentencia con checksum correcto
    gnss_fix_t fix;
    uint32_t fix_at_ms;
} gnss_reader_t;

// max_age_ms: pasado ese tiempo sin una posición nueva deja de informarse la última.
void gnss_reader_init(gnss_reader_t *reader, uint32_t max_age_ms);

// Bytes recibidos, en orden. now_ms es un reloj monotónico que puede dar la vuelta.
void gnss_reader_feed(gnss_reader_t *reader, const uint8_t *data, size_t length, uint32_t now_ms);

// Estado y posición a la hora now_ms. fix puede ser NULL; solo es válido con GNSS_FIX.
gnss_state_t gnss_reader_get(gnss_reader_t *reader, uint32_t now_ms, gnss_fix_t *fix);

// "no_data", "no_fix" o "fix".
const char *gnss_state_name(gnss_state_t state);

#endif
