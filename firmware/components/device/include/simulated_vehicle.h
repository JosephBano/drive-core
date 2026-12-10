#ifndef DRIVECORE_SIMULATED_VEHICLE_H
#define DRIVECORE_SIMULATED_VEHICLE_H

#include "vehicle_adapter.h"

typedef struct {
    bool engine_on;
    unsigned step; // misma fase para todas las solicitudes de una muestra
    bool connected;
} simulated_vehicle_t;

// El llamador conserva vehicle y ajusta engine_on y step antes de cada ciclo.
// Con vehicle == NULL devuelve una interfaz vacía.
vehicle_adapter_t simulated_vehicle_adapter(simulated_vehicle_t *vehicle);

#endif
