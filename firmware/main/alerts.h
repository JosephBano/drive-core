#ifndef DRIVECORE_ALERTS_H
#define DRIVECORE_ALERTS_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool active;
    char reason[16];
} alert_t;

typedef struct {
    double rpm_max;       // RPM desde las que avisa; 0 = sin aviso por RPM
    double coolant_max_c; // temperatura del refrigerante desde la que avisa
} alerts_config_t;

// En un vehículo real: 85-95 °C es la temperatura normal de un motor caliente (el Aveo
// marcó 90 °C el 2026-12-09), así que el aviso empieza en 105 °C. Valor provisional hasta
// validarlo por vehículo (M3). Sin aviso por RPM: el régimen alto no es una falla.
#define ALERTS_CONFIG_VEHICLE {.rpm_max = 0.0, .coolant_max_c = 105.0}
// Simulación (Wokwi): el ciclo de obd_simulate llega a 2800 RPM y 89 °C, y la demostración
// debe mostrar los avisos.
#define ALERTS_CONFIG_DEMO {.rpm_max = 2600.0, .coolant_max_c = 85.0}

// first_dtc apunta al primer código decodificado o es NULL si no hay DTC. config NULL usa
// ALERTS_CONFIG_VEHICLE.
alert_t alerts_evaluate(const alerts_config_t *config, double rpm, double coolant_c,
                        const char *first_dtc);

#ifdef __cplusplus
}
#endif

#endif
