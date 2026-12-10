#include "telemetry_v3.h"

#include <inttypes.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    char *buffer;
    size_t size;
    size_t length;
    bool failed;
} json_t;

static void append(json_t *json, const char *format, ...)
{
    if (json->failed) {
        return;
    }
    char *dest = json->length < json->size ? json->buffer + json->length : NULL;
    va_list args;
    va_start(args, format);
    int written = vsnprintf(dest, dest ? json->size - json->length : 0, format, args);
    va_end(args);
    if (written < 0) {
        json->failed = true;
    } else {
        json->length += (size_t)written;
    }
}

bool telemetry_trip_id_valid(const char *id)
{
    if (!id || !*id || strlen(id) > TELEMETRY_TRIP_ID_MAX ||
        strcmp(id, ".") == 0 || strcmp(id, "..") == 0) {
        return false;
    }
    return id[strspn(id, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-")] == '\0';
}

static void append_metadata(json_t *json, const char *value, size_t max_length)
{
    if (!value || !*value || strlen(value) > max_length) {
        json->failed = true;
        return;
    }
    append(json, "\"");
    for (const char *c = value; *c; ++c) {
        const unsigned char byte = (unsigned char)*c;
        if (byte < 0x20 || byte > 0x7e) {
            json->failed = true;
            return;
        }
        append(json, "%s%c", *c == '"' || *c == '\\' ? "\\" : "", *c);
    }
    append(json, "\"");
}

int telemetry_format_session_json(const telemetry_session_t *session, char *buffer, size_t size)
{
    if (!session || !telemetry_trip_id_valid(session->trip_id) || (!buffer && size != 0)) {
        return -1;
    }
    json_t json = {.buffer = buffer, .size = size};
    append(&json, "{\"type\":\"session\",\"version\":1,\"trip_id\":\"%s\",\"device_id\":",
           session->trip_id);
    append_metadata(&json, session->device_id, 64);
    append(&json, ",\"firmware\":");
    append_metadata(&json, session->firmware, 32);
    append(&json, ",\"vehicle\":{");
    const bool has_vin = session->vin && strlen(session->vin) == OBD_VIN_LENGTH &&
                         strspn(session->vin, "ABCDEFGHJKLMNPRSTUVWXYZ0123456789") == OBD_VIN_LENGTH;
    if (has_vin) {
        append(&json, "\"vin\":\"%s\"", session->vin);
    }
    const char *protocol = obd_protocol_id(session->protocol);
    if (protocol) {
        append(&json, "%s\"protocol\":\"%s\"", has_vin ? "," : "", protocol);
    }
    append(&json, "},\"catalog_version\":%" PRIu32, OBD_CATALOG_VERSION);
    if (session->supported_pids) {
        append(&json, ",\"supported_pids\":[");
        const char *separator = "";
        for (unsigned pid = 1; pid <= UINT8_MAX; ++pid) {
            if (pid % 0x20 != 0 && obd_pid_set_has(session->supported_pids, (uint8_t)pid)) {
                append(&json, "%s\"01:%02X\"", separator, pid);
                separator = ",";
            }
        }
        append(&json, "]");
    }
    append(&json, "}");
    return json.failed ? -1 : (int)json.length;
}

static void append_gnss(json_t *json, const gnss_fix_t *fix)
{
    if (!fix || !fix->valid || !(fix->latitude >= -90 && fix->latitude <= 90) ||
        !(fix->longitude >= -180 && fix->longitude <= 180)) {
        append(json, "{\"valid\":false}");
        return;
    }
    append(json, "{\"valid\":true,\"lat\":%.6f,\"lon\":%.6f", fix->latitude, fix->longitude);
    if (fix->speed_kmh >= 0 && fix->speed_kmh <= 500) {
        append(json, ",\"speed_kmh\":%.1f", fix->speed_kmh);
    }
    append(json, "}");
}

static bool valid_dtc(const char code[6])
{
    return code[5] == '\0' && code[0] && strchr("PCBU", code[0]) &&
           code[1] >= '0' && code[1] <= '3' && strspn(code + 2, "0123456789ABCDEF") == 3;
}

static void append_dtcs(json_t *json, const dtc_monitor_t *dtc)
{
    const dtc_list_t *lists[] = {&dtc->stored, &dtc->pending, &dtc->permanent};
    const char *seen[3 * DTC_MONITOR_MAX_CODES];
    size_t count = 0;
    for (size_t i = 0; i < sizeof lists / sizeof lists[0]; ++i) {
        for (size_t j = 0; j < lists[i]->count && j < DTC_MONITOR_MAX_CODES; ++j) {
            const char *code = lists[i]->codes[j];
            if (!valid_dtc(code)) {
                continue;
            }
            size_t found = 0;
            while (found < count && strcmp(seen[found], code) != 0) {
                ++found;
            }
            if (found == count) {
                append(json, "%s\"%s\"", count == 0 ? "" : ",", code);
                seen[count++] = code;
            }
        }
    }
}

int telemetry_format_json_v3(const telemetry_sample_t *sample, const telemetry_values_t *values,
                             bool simulated, uint64_t uptime_ms, const gnss_fix_t *gnss,
                             const dtc_monitor_t *dtc, char *buffer, size_t size)
{
    if (!sample || (!buffer && size != 0)) {
        return -1;
    }
    json_t json = {.buffer = buffer, .size = size};
    append(&json, "{\"type\":\"sample\",\"version\":3,\"sequence\":%u,\"uptime_ms\":%" PRIu64
                  ",\"params\":{", sample->sequence, uptime_ms);
    const char *separator = "";
    if (values) {
        for (unsigned i = 0; i < OBD_PARAM_COUNT; ++i) {
            if (values->present[i] && isfinite(values->values[i])) {
                append(&json, "%s\"%s\":{\"v\":%.15g,\"src\":\"%s\"}", separator,
                       OBD_PARAMS[i].id, values->values[i], simulated ? "sim" : "j1979");
                separator = ",";
            }
        }
    }
    if (sample->has_battery_v && sample->battery_v >= 0 && sample->battery_v <= 40) {
        append(&json, "%s\"vehicle.battery_voltage\":{\"v\":%.15g,\"src\":\"%s\"}",
               separator, sample->battery_v, simulated ? "sim" : "adapter");
    }
    append(&json, "},\"gnss\":");
    append_gnss(&json, gnss);
    append(&json, ",\"dtcs\":[");
    if (dtc) {
        append_dtcs(&json, dtc);
    }
    append(&json, "]}");
    return json.failed ? -1 : (int)json.length;
}
