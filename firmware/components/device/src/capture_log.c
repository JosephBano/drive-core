#include "capture_log.h"

#include <stdio.h>
#include <string.h>

#define PREFIX "capture-"
#define SUFFIX ".jsonl"
#define HEX "0123456789abcdef"
#define MAX_PARTS 999

enum { TRIP_LENGTH = 26, PART_LENGTH = 4 }; // "t" + 16 + "-" + 8; "-NNN"

bool capture_log_init(capture_log_t *log, capture_fs_t fs, const capture_limits_t *limits)
{
    if (!log || !fs.append || !fs.list || !fs.remove || !fs.free_bytes || !limits ||
        limits->max_file < CAPTURE_LOG_BUFFER || limits->max_total < limits->max_file) {
        return false;
    }
    memset(log, 0, sizeof *log);
    log->fs = fs;
    log->limits = *limits;
    return true;
}

// text empieza por un identificador de telemetry_format_trip_id.
static bool starts_with_trip(const char *text)
{
    return text[0] == 't' && strspn(text + 1, HEX) == 16 && text[17] == '-' &&
           strspn(text + 18, HEX) == 8;
}

// Longitud de un nombre de captura sin la extensión; 0 si el archivo no es una captura.
static size_t stem_length(const char *name)
{
    const size_t prefix = sizeof PREFIX - 1;
    if (strncmp(name, PREFIX, prefix) != 0 || !starts_with_trip(name + prefix)) {
        return 0;
    }
    size_t length = prefix + TRIP_LENGTH;
    if (name[length] == '-' && strspn(name + length + 1, "0123456789") == PART_LENGTH - 1) {
        length += PART_LENGTH;
    }
    return strcmp(name + length, SUFFIX) == 0 ? length : 0;
}

// Compara sin la extensión: X va antes que X-002.
static bool older(const char *a, const char *b)
{
    const size_t a_length = stem_length(a);
    const size_t b_length = stem_length(b);
    const int order = strncmp(a, b, a_length < b_length ? a_length : b_length);
    return order < 0 || (order == 0 && a_length < b_length);
}

typedef struct {
    const char *current;
    uint64_t total;
    char oldest[CAPTURE_LOG_NAME_MAX]; // "" = no hay otra captura
} scan_t;

static void visit(void *arg, const char *name, uint64_t size)
{
    scan_t *scan = arg;
    if (stem_length(name) == 0 || strcmp(name, scan->current) == 0) {
        return;
    }
    scan->total += size;
    if (scan->oldest[0] == '\0' || older(name, scan->oldest)) {
        strcpy(scan->oldest, name); // cabe: stem_length fija su largo
    }
}

// Deja sitio para un archivo completo, borrando las capturas más antiguas.
static bool make_room(const capture_log_t *log)
{
    const capture_limits_t *limits = &log->limits;
    for (;;) {
        scan_t scan = {.current = log->name};
        uint64_t free_bytes = 0;
        if (!log->fs.list(log->fs.context, visit, &scan) ||
            !log->fs.free_bytes(log->fs.context, &free_bytes)) {
            return false;
        }
        if (scan.total + limits->max_file <= limits->max_total &&
            free_bytes >= limits->reserve + limits->max_file) {
            return true;
        }
        if (scan.oldest[0] == '\0' || !log->fs.remove(log->fs.context, scan.oldest)) {
            return false;
        }
    }
}

static bool open_part(capture_log_t *log)
{
    if (log->part == MAX_PARTS) {
        return false;
    }
    ++log->part;
    log->size = 0;
    char part[16] = "";
    if (log->part > 1) {
        snprintf(part, sizeof part, "-%03u", log->part);
    }
    snprintf(log->name, sizeof log->name, PREFIX "%s%s" SUFFIX, log->trip_id, part);
    return make_room(log);
}

bool capture_log_flush(capture_log_t *log)
{
    if (!log) {
        return false;
    }
    const size_t used = log->used;
    log->used = 0;
    if (log->failed || used == 0) {
        return !log->failed;
    }
    if ((log->name[0] == '\0' || log->size + used > log->limits.max_file) && !open_part(log)) {
        log->failed = true;
        return false;
    }
    if (!log->fs.append(log->fs.context, log->name, log->buffer, used)) {
        log->failed = true;
        return false;
    }
    log->size += (uint32_t)used;
    return true;
}

void capture_log_set_trip(capture_log_t *log, const char *trip_id)
{
    if (!log || (trip_id && strcmp(trip_id, log->trip_id) == 0)) {
        return;
    }
    capture_log_flush(log);
    log->trip_id[0] = '\0';
    log->name[0] = '\0';
    log->part = 0;
    if (trip_id && strlen(trip_id) == TRIP_LENGTH && starts_with_trip(trip_id)) {
        strcpy(log->trip_id, trip_id);
    }
}

void capture_log_add(capture_log_t *log, const char *line, size_t length)
{
    if (!log || !line || log->failed || log->trip_id[0] == '\0' || length > sizeof log->buffer) {
        return;
    }
    if (log->used + length > sizeof log->buffer && !capture_log_flush(log)) {
        return;
    }
    memcpy(log->buffer + log->used, line, length);
    log->used += length;
}
