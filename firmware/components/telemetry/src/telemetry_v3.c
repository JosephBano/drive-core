#include "telemetry_v3.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    char *buffer;
    size_t size;
    size_t length;
    bool failed;
} json_t;

static void append_bytes(json_t *json, const char *text, size_t length)
{
    if (json->failed) {
        return;
    }
    if (json->length < json->size) {
        const size_t available = json->size - json->length - 1;
        const size_t copied = length < available ? length : available;
        memcpy(json->buffer + json->length, text, copied);
        json->buffer[json->length + copied] = '\0';
    }
    json->length += length;
}

static void append_text(json_t *json, const char *text)
{
    append_bytes(json, text, strlen(text));
}

static void append_number(json_t *json, const char *number, int length, size_t capacity)
{
    if (length <= 0 || (size_t)length >= capacity) {
        json->failed = true;
    } else {
        append_bytes(json, number, (size_t)length);
    }
}

static void append_uint(json_t *json, uint64_t value)
{
    char number[21];
    const int length = snprintf(number, sizeof number, "%" PRIu64, value);
    append_number(json, number, length, sizeof number);
}

// Los parámetros usan cifras significativas. El GNSS conserva su precisión fija.
static void append_real(json_t *json, double value, int decimals)
{
    char number[32];
    const int length = decimals < 0 ? snprintf(number, sizeof number, "%.15g", value)
                                   : snprintf(number, sizeof number, "%.*f", decimals, value);
    append_number(json, number, length, sizeof number);
}

bool telemetry_trip_id_valid(const char *id)
{
    if (!id || !*id || strlen(id) > TELEMETRY_TRIP_ID_MAX ||
        strcmp(id, ".") == 0 || strcmp(id, "..") == 0) {
        return false;
    }
    return id[strspn(id, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-")] == '\0';
}

void telemetry_format_trip_id(char id[TELEMETRY_TRIP_ID_MAX + 1], uint64_t boot_id,
                              uint32_t number)
{
    snprintf(id, TELEMETRY_TRIP_ID_MAX + 1, "t%016" PRIx64 "-%08" PRIx32, boot_id, number);
}

static void append_quoted(json_t *json, const char *value)
{
    append_text(json, "\"");
    for (const char *c = value; *c; ++c) {
        const unsigned char byte = (unsigned char)*c;
        if (byte < 0x20 || byte > 0x7e) {
            json->failed = true;
            return;
        }
        if (*c == '"' || *c == '\\') {
            append_text(json, "\\");
        }
        append_bytes(json, c, 1);
    }
    append_text(json, "\"");
}

static void append_metadata(json_t *json, const char *value, size_t max_length)
{
    if (!value || !*value || strlen(value) > max_length) {
        json->failed = true;
        return;
    }
    append_quoted(json, value);
}

int telemetry_format_session_json(const telemetry_session_t *session, char *buffer, size_t size)
{
    if (!session || !telemetry_trip_id_valid(session->trip_id) || (!buffer && size != 0)) {
        return -1;
    }
    json_t json = {.buffer = buffer, .size = size};
    append_text(&json, "{\"type\":\"session\",\"version\":1,\"trip_id\":");
    append_quoted(&json, session->trip_id);
    append_text(&json, ",\"device_id\":");
    append_metadata(&json, session->device_id, 64);
    append_text(&json, ",\"firmware\":");
    append_metadata(&json, session->firmware, 32);
    append_text(&json, ",\"vehicle\":{");
    const bool has_vin = session->vin && strlen(session->vin) == OBD_VIN_LENGTH &&
                         strspn(session->vin, "ABCDEFGHJKLMNPRSTUVWXYZ0123456789") == OBD_VIN_LENGTH;
    if (has_vin) {
        append_text(&json, "\"vin\":");
        append_quoted(&json, session->vin);
    }
    const char *protocol = obd_protocol_id(session->protocol);
    if (protocol) {
        append_text(&json, has_vin ? ",\"protocol\":" : "\"protocol\":");
        append_quoted(&json, protocol);
    }
    append_text(&json, "},\"catalog_version\":");
    append_uint(&json, OBD_CATALOG_VERSION);
    if (session->supported_pids) {
        append_text(&json, ",\"supported_pids\":[");
        const char hex[] = "0123456789ABCDEF";
        const char *separator = "";
        for (unsigned pid = 1; pid <= UINT8_MAX; ++pid) {
            if (pid % 0x20 != 0 && obd_pid_set_has(session->supported_pids, (uint8_t)pid)) {
                const char digits[] = {hex[pid >> 4], hex[pid & 0x0f], '\0'};
                append_text(&json, separator);
                append_text(&json, session->j1979_2 ? "\"22:F4" : "\"01:");
                append_text(&json, digits);
                append_text(&json, "\"");
                separator = ",";
            }
        }
        append_text(&json, "]");
    }
    append_text(&json, "}");
    return json.failed ? -1 : (int)json.length;
}

static void append_gnss(json_t *json, const gnss_fix_t *fix)
{
    if (!fix || !fix->valid || !(fix->latitude >= -90 && fix->latitude <= 90) ||
        !(fix->longitude >= -180 && fix->longitude <= 180)) {
        append_text(json, "{\"valid\":false}");
        return;
    }
    append_text(json, "{\"valid\":true,\"lat\":");
    append_real(json, fix->latitude, 6);
    append_text(json, ",\"lon\":");
    append_real(json, fix->longitude, 6);
    if (fix->speed_kmh >= 0 && fix->speed_kmh <= 500) {
        append_text(json, ",\"speed_kmh\":");
        append_real(json, fix->speed_kmh, 1);
    }
    append_text(json, "}");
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
                append_text(json, count == 0 ? "" : ",");
                append_quoted(json, code);
                seen[count++] = code;
            }
        }
    }
}

static void append_parameter(json_t *json, const char *id, double value, const char *source)
{
    append_quoted(json, id);
    append_text(json, ":{\"v\":");
    append_real(json, value, -1);
    append_text(json, ",\"src\":");
    append_quoted(json, source);
    append_text(json, "}");
}

int telemetry_format_json_v3(const telemetry_sample_t *sample, const telemetry_values_t *values,
                             const char *source, uint64_t uptime_ms, const gnss_fix_t *gnss,
                             const dtc_monitor_t *dtc, char *buffer, size_t size)
{
    if (!sample || !source || (!buffer && size != 0)) {
        return -1;
    }
    json_t json = {.buffer = buffer, .size = size};
    append_text(&json, "{\"type\":\"sample\",\"version\":3,\"sequence\":");
    append_uint(&json, sample->sequence);
    append_text(&json, ",\"uptime_ms\":");
    append_uint(&json, uptime_ms);
    append_text(&json, ",\"params\":{");
    const char *separator = "";
    if (values) {
        for (unsigned i = 0; i < OBD_PARAM_COUNT; ++i) {
            if (values->present[i] && isfinite(values->values[i])) {
                append_text(&json, separator);
                append_parameter(&json, OBD_PARAMS[i].id, values->values[i], source);
                separator = ",";
            }
        }
    }
    if (sample->has_battery_v && sample->battery_v >= 0 && sample->battery_v <= 40) {
        append_text(&json, separator);
        append_parameter(&json, "vehicle.battery_voltage", sample->battery_v,
                         strcmp(source, "sim") == 0 ? source : "adapter");
    }
    append_text(&json, "},\"gnss\":");
    append_gnss(&json, gnss);
    append_text(&json, ",\"dtcs\":[");
    if (dtc) {
        append_dtcs(&json, dtc);
    }
    append_text(&json, "]}");
    return json.failed ? -1 : (int)json.length;
}
