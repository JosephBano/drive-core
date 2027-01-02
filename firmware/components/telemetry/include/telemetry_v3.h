#ifndef DRIVECORE_TELEMETRY_V3_H
#define DRIVECORE_TELEMETRY_V3_H

#include "telemetry.h"

#define TELEMETRY_TRIP_ID_MAX 31
// Incluye una sesión con los 248 PID, escritos como DID de J1979-2, y el terminador NUL.
#define TELEMETRY_V3_JSON_MAX 3072

typedef struct {
    const char *trip_id;
    const char *device_id; // ASCII imprimible, hasta 64 caracteres
    const char *firmware;  // ASCII imprimible, hasta 32 caracteres
    const char *vin;       // VIN opcional, se omite si no es válido
    obd_protocol_t protocol;
    const obd_pid_set_t *supported_pids; // NULL si son desconocidos
    bool j1979_2; // los PID se leen como DID: "22:F40C" en vez de "01:0C"
} telemetry_session_t;

bool telemetry_trip_id_valid(const char *id);
// "t<arranque>-<viaje>" en hexadecimal: en orden alfabético queda el de creación.
void telemetry_format_trip_id(char id[TELEMETRY_TRIP_ID_MAX + 1], uint64_t boot_id,
                              uint32_t number);
// Longitud como snprintf, sin LF. -1 si no se puede serializar el registro.
int telemetry_format_session_json(const telemetry_session_t *session, char *buffer, size_t size);
// source es la fuente de los parámetros del vehículo: "sim", "j1979" o "j1979-2".
int telemetry_format_json_v3(const telemetry_sample_t *sample, const telemetry_values_t *values,
                             const char *source, uint64_t uptime_ms, const gnss_fix_t *gnss,
                             const dtc_monitor_t *dtc, char *buffer, size_t size);

#endif
