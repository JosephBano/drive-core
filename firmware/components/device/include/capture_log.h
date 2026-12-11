#ifndef DRIVECORE_CAPTURE_LOG_H
#define DRIVECORE_CAPTURE_LOG_H

// Archivos de captura en la microSD: capture-<viaje>.jsonl y, al llegar al tamaño máximo,
// capture-<viaje>-002.jsonl, -003... Al alcanzar el total se borran las capturas más
// antiguas (el viaje empieza por el número de arranque, así que se ordenan por nombre).
// Nunca toca otros archivos.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CAPTURE_LOG_BUFFER 4096
#define CAPTURE_LOG_NAME_MAX 64

// Acceso al directorio de capturas. Todas son obligatorias; false = error.
typedef struct {
    // Añade al final del archivo; lo crea si no existe.
    bool (*append)(void *context, const char *name, const char *data, size_t length);
    // Recorre los archivos del directorio (los que no son capturas se ignoran).
    bool (*list)(void *context, void (*visit)(void *arg, const char *name, uint64_t size),
                 void *arg);
    bool (*remove)(void *context, const char *name);
    bool (*free_bytes)(void *context, uint64_t *bytes);
    void *context;
} capture_fs_t;

typedef struct {
    uint32_t max_file;  // al menos CAPTURE_LOG_BUFFER
    uint64_t max_total; // de todas las capturas; al menos max_file
    uint64_t reserve;   // espacio que se deja libre para la telemetría
} capture_limits_t;

#define CAPTURE_LIMITS_DEFAULT {4u << 20, 64ull << 20, 32ull << 20}

typedef struct {
    capture_fs_t fs;
    capture_limits_t limits;
    bool failed; // un error o falta de espacio: suspendida hasta volver a init
    char trip_id[32];
    char name[CAPTURE_LOG_NAME_MAX]; // "" = el archivo aún no se abre
    unsigned part;
    uint32_t size; // del archivo actual
    size_t used;
    char buffer[CAPTURE_LOG_BUFFER];
} capture_log_t;

bool capture_log_init(capture_log_t *log, capture_fs_t fs, const capture_limits_t *limits);

// Cambia de viaje; lo pendiente se vuelca en el anterior. Con un identificador que no sea
// de telemetry_format_trip_id no se guarda nada.
void capture_log_set_trip(capture_log_t *log, const char *trip_id);

// Guarda una línea completa en el búfer; lo vuelca si no cabe.
void capture_log_add(capture_log_t *log, const char *line, size_t length);

// Vuelca el búfer. Devuelve false si la captura está suspendida (log->failed).
bool capture_log_flush(capture_log_t *log);

#endif
