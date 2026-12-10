#include "sync_proto.h"

#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool append_fmt(char *buf, size_t size, size_t *pos, const char *text)
{
    size_t len = strlen(text);
    if (*pos + len >= size) {
        return false;
    }
    memcpy(buf + *pos, text, len + 1);
    *pos += len;
    return true;
}

static bool valid_vin(const char *vin)
{
    if (strlen(vin) != 17) {
        return false;
    }
    for (const char *c = vin; *c != '\0'; ++c) {
        bool digit = *c >= '0' && *c <= '9';
        bool letter = *c >= 'A' && *c <= 'Z' && *c != 'I' && *c != 'O' && *c != 'Q';
        if (!digit && !letter) {
            return false;
        }
    }
    return true;
}

// Identificadores de protocolo: minúsculas, dígitos y guiones.
static bool valid_protocol_id(const char *id)
{
    size_t len = strlen(id);
    if (len == 0 || len > 32) {
        return false;
    }
    for (const char *c = id; *c != '\0'; ++c) {
        if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-')) {
            return false;
        }
    }
    return true;
}

int sync_format_status_json(const sync_device_status_t *status, char *buffer, size_t size)
{
    if (!status || !status->device_id || !status->firmware_version || !buffer || size == 0 ||
        (status->vin && !valid_vin(status->vin)) ||
        (status->protocol && !valid_protocol_id(status->protocol))) {
        return -1;
    }

    int written = snprintf(
        buffer, size,
        "{\"protocol_version\":1,\"device_id\":\"%s\",\"firmware_version\":\"%s\","
        "\"sd_ok\":%s,\"obd_reading\":%s,\"gnss_fix\":%s,\"audio_muted\":%s,"
        "\"pending_trips\":%u,\"active_dtcs\":[",
        status->device_id, status->firmware_version,
        status->sd_ok ? "true" : "false",
        status->obd_reading ? "true" : "false",
        status->gnss_fix ? "true" : "false",
        status->audio_muted ? "true" : "false",
        status->pending_trips);
    if (written < 0 || (size_t)written >= size) {
        return -1;
    }

    size_t pos = (size_t)written;
    for (size_t i = 0; i < status->active_dtc_count; ++i) {
        if (i > 0 && !append_fmt(buffer, size, &pos, ",")) {
            return -1;
        }
        char item[16];
        int n = snprintf(item, sizeof item, "\"%.5s\"", status->active_dtcs[i]);
        if (n < 0 || (size_t)n >= sizeof item || !append_fmt(buffer, size, &pos, item)) {
            return -1;
        }
    }

    if (!append_fmt(buffer, size, &pos, "]")) {
        return -1;
    }
    const char *optional[][2] = {{"vin", status->vin}, {"protocol", status->protocol}};
    for (size_t i = 0; i < sizeof optional / sizeof optional[0]; ++i) {
        if (!optional[i][1]) {
            continue;
        }
        char item[64];
        int n = snprintf(item, sizeof item, ",\"%s\":\"%s\"", optional[i][0], optional[i][1]);
        if (n < 0 || (size_t)n >= sizeof item || !append_fmt(buffer, size, &pos, item)) {
            return -1;
        }
    }
    if (status->supported_pids) {
        const char *separator = "";
        if (!append_fmt(buffer, size, &pos, ",\"supported_pids\":[")) {
            return -1;
        }
        for (unsigned pid = 0; pid <= UINT8_MAX; ++pid) {
            // 00, 20, 40... no son datos: anuncian el bloque siguiente.
            if (pid % 0x20 == 0 || !obd_pid_set_has(status->supported_pids, (uint8_t)pid)) {
                continue;
            }
            char item[16];
            snprintf(item, sizeof item, "%s\"%02X\"", separator, pid);
            if (!append_fmt(buffer, size, &pos, item)) {
                return -1;
            }
            separator = ",";
        }
        if (!append_fmt(buffer, size, &pos, "]")) {
            return -1;
        }
    }
    if (!append_fmt(buffer, size, &pos, "}")) {
        return -1;
    }
    return (int)pos;
}

bool sync_parse_samples_query(const char *query, sync_cursor_t *cursor)
{
    if (!cursor) {
        return false;
    }

    cursor->after_sequence = -1;
    cursor->limit = 100;

    if (!query || query[0] == '\0') {
        return true;
    }

    const char *p = query;
    while (*p != '\0') {
        const char *amp = strchr(p, '&');
        size_t part_len = amp ? (size_t)(amp - p) : strlen(p);

        if (part_len > 15 && strncmp(p, "after_sequence=", 15) == 0) {
            char val[32];
            size_t vlen = part_len - 15;
            if (vlen == 0 || vlen >= sizeof val) {
                return false;
            }
            memcpy(val, p + 15, vlen);
            val[vlen] = '\0';

            char *end = NULL;
            long long parsed = strtoll(val, &end, 10);
            if (end == val || *end != '\0' || parsed < -1 || parsed > UINT32_MAX) {
                return false;
            }
            cursor->after_sequence = (int64_t)parsed;
        } else if (part_len > 6 && strncmp(p, "limit=", 6) == 0) {
            char val[16];
            size_t vlen = part_len - 6;
            if (vlen == 0 || vlen >= sizeof val) {
                return false;
            }
            memcpy(val, p + 6, vlen);
            val[vlen] = '\0';

            char *end = NULL;
            long parsed = strtol(val, &end, 10);
            if (end == val || *end != '\0' || parsed <= 0) {
                return false;
            }
            if (parsed > 200) {
                parsed = 200;
            }
            cursor->limit = (unsigned)parsed;
        }

        if (!amp) {
            break;
        }
        p = amp + 1;
    }

    return true;
}

static const char *find_json_key(const char *json, const char *key)
{
    char pattern[48];
    int n = snprintf(pattern, sizeof pattern, "\"%s\"", key);
    if (n <= 0 || (size_t)n >= sizeof pattern) {
        return NULL;
    }
    const char *pos = strstr(json, pattern);
    if (!pos) {
        return NULL;
    }
    pos += n;
    while (*pos && isspace((unsigned char)*pos)) {
        ++pos;
    }
    if (*pos != ':') {
        return NULL;
    }
    ++pos;
    while (*pos && isspace((unsigned char)*pos)) {
        ++pos;
    }
    return pos;
}

static bool parse_u32_field(const char *json, const char *key, uint32_t *out)
{
    const char *val = find_json_key(json, key);
    if (!val || !isdigit((unsigned char)*val)) {
        return false;
    }
    char *end = NULL;
    unsigned long long parsed = strtoull(val, &end, 10);
    if (end == val || parsed > UINT32_MAX) {
        return false;
    }
    *out = (uint32_t)parsed;
    return true;
}

bool sync_parse_ack_json(const char *body, sync_ack_t *ack)
{
    if (!body || !ack) {
        return false;
    }

    const char *tid = find_json_key(body, "trip_id");
    if (!tid || *tid != '"') {
        return false;
    }
    ++tid;
    const char *end_quote = strchr(tid, '"');
    if (!end_quote) {
        return false;
    }
    size_t tid_len = (size_t)(end_quote - tid);
    if (tid_len == 0 || tid_len >= sizeof ack->trip_id) {
        return false;
    }

    uint32_t last_seq = 0;
    uint32_t count = 0;
    if (!parse_u32_field(body, "last_sequence", &last_seq) ||
        !parse_u32_field(body, "sample_count", &count) || count == 0) {
        return false;
    }

    memcpy(ack->trip_id, tid, tid_len);
    ack->trip_id[tid_len] = '\0';
    ack->last_sequence = last_seq;
    ack->sample_count = count;
    return true;
}

int sync_format_ack_response_json(const char *trip_id, bool accepted, char *buffer, size_t size)
{
    if (!trip_id || !buffer || size == 0) {
        return -1;
    }
    int n = snprintf(buffer, size,
                     "{\"accepted\":%s,\"trip_id\":\"%s\",\"synced\":%s}",
                     accepted ? "true" : "false",
                     trip_id,
                     accepted ? "true" : "false");
    if (n < 0 || (size_t)n >= size) {
        return -1;
    }
    return n;
}
