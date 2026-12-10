#ifndef DRIVECORE_SYNC_PROTO_H
#define DRIVECORE_SYNC_PROTO_H

#include "obd_pids.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Búfer suficiente para sync_format_status_json en el peor caso: los 248 PIDs, los DTC que
// guarda dtc_monitor, e identificador y versión de hasta 32 caracteres.
#define SYNC_STATUS_JSON_MAX 2048

typedef struct {
    const char *device_id;
    const char *firmware_version;
    bool sd_ok;
    bool obd_reading;
    bool gnss_fix;
    bool audio_muted;
    unsigned pending_trips;
    const char (*active_dtcs)[6];
    size_t active_dtc_count;
    // Opcionales (NULL = se omiten). El VIN identifica el vehículo: es dato personal.
    const char *vin;      // 17 caracteres ISO 3779
    const char *protocol; // identificador de elm327_protocol_id()
    const obd_pid_set_t *supported_pids; // servicio 01, de todas las ECU (obd_pids_t.all)
} sync_device_status_t;

typedef struct {
    int64_t after_sequence;
    unsigned limit;
} sync_cursor_t;

typedef struct {
    char trip_id[32];
    uint32_t last_sequence;
    uint32_t sample_count;
} sync_ack_t;

// Serializa la respuesta JSON de GET /api/v1/status.
int sync_format_status_json(const sync_device_status_t *status, char *buffer, size_t size);

// Parsea query string "after_sequence=99&limit=50" con valores seguros por defecto.
bool sync_parse_samples_query(const char *query, sync_cursor_t *cursor);

// Parsea el cuerpo JSON de POST /api/v1/trips/{id}/ack.
bool sync_parse_ack_json(const char *body, sync_ack_t *ack);

// Serializa la respuesta JSON de confirmación de ACK.
int sync_format_ack_response_json(const char *trip_id, bool accepted, char *buffer, size_t size);

#endif
