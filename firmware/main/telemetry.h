#ifndef DRIVECORE_TELEMETRY_H
#define DRIVECORE_TELEMETRY_H

#include "obd.h"

typedef struct {
    unsigned sequence;
    double rpm;
    double speed_kmh;
    double coolant_c;
} telemetry_sample_t;

// Lee RPM, velocidad y temperatura. Solo modifica sample si las tres lecturas son válidas.
bool telemetry_collect(const obd_transport_t *transport, unsigned sequence, telemetry_sample_t *sample);

// Obtiene una muestra simulada decodificada a partir del paso indicado.
bool telemetry_collect_simulated(unsigned step, telemetry_sample_t *sample);

// Serializa una muestra simulada según el contrato telemetry-v1, sin salto de línea.
int telemetry_format_json(const telemetry_sample_t *sample, char *buffer, size_t size);

// Genera y serializa una muestra simulada. Devuelve false si no cabe en buffer.
bool telemetry_format_simulated(unsigned step, char *buffer, size_t size);

#endif
