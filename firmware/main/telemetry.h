#ifndef DRIVECORE_TELEMETRY_H
#define DRIVECORE_TELEMETRY_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    unsigned sequence;
    double rpm;
    double speed_kmh;
    double coolant_c;
} telemetry_sample_t;

// Obtiene una muestra simulada decodificada a partir del paso indicado.
bool telemetry_collect_simulated(unsigned step, telemetry_sample_t *sample);

// Serializa una muestra al formato JSONL (sin salto de línea final).
int telemetry_format_json(const telemetry_sample_t *sample, char *buffer, size_t size);

// Emite una muestra completa por línea. Devuelve false si no se pudo emitir.
bool telemetry_print_simulated(unsigned step);

#endif
