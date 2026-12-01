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

// first_dtc apunta al primer código decodificado o es NULL si no hay DTC.
alert_t alerts_evaluate(double rpm, double coolant_c, const char *first_dtc);

#ifdef __cplusplus
}
#endif

#endif
