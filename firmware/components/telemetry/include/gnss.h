#ifndef DRIVECORE_GNSS_H
#define DRIVECORE_GNSS_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    bool valid;
    double latitude;
    double longitude;
    double speed_kmh;
} gnss_fix_t;

// Genera una sentencia NMEA $GNRMC simulada con checksum XOR válido.
size_t gnss_simulate_rmc(unsigned step, char *buffer, size_t size);

// Valida checksum y decodifica una sentencia NMEA $GPRMC / $GNRMC.
bool gnss_parse_rmc(const char *sentence, gnss_fix_t *fix);

// Posición reproducible de la demo, decodificada desde una sentencia RMC simulada.
gnss_fix_t gnss_simulate_fix(unsigned step);

#endif
