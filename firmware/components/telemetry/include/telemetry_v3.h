#ifndef DRIVECORE_TELEMETRY_V3_H
#define DRIVECORE_TELEMETRY_V3_H

#include "telemetry.h"

#define TELEMETRY_TRIP_ID_MAX 31
// Incluye una sesión con los 248 PID de servicio 01 y el terminador NUL.
#define TELEMETRY_V3_JSON_MAX 2560

typedef struct {
    const char *trip_id;
    const char *device_id; // ASCII imprimible, hasta 64 caracteres
    const char *firmware;  // ASCII imprimible, hasta 32 caracteres
    const char *vin;       // VIN opcional, se omite si no es válido
    obd_protocol_t protocol;
    const obd_pid_set_t *supported_pids; // NULL si son desconocidos
} telemetry_session_t;

bool telemetry_trip_id_valid(const char *id);
// Longitud como snprintf, sin LF. -1 si no se puede serializar el registro.
int telemetry_format_session_json(const telemetry_session_t *session, char *buffer, size_t size);
int telemetry_format_json_v3(const telemetry_sample_t *sample, const telemetry_values_t *values,
                             bool simulated, uint64_t uptime_ms, const gnss_fix_t *gnss,
                             const dtc_monitor_t *dtc, char *buffer, size_t size);

#endif
