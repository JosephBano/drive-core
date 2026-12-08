#include "elm327.h"
#include "obd.h"
#include "obd_policy.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

const char *const ELM327_INIT_COMMANDS[] = {
    "ATZ",   // Reinicio del adaptador
    "ATE0",  // Desactivar eco de comandos
    "ATL0",  // Desactivar saltos de línea extra
    "ATS0",  // Desactivar espacios entre bytes hex
    "ATH0",  // Ocultar cabeceras de trama CAN/ISO
    "ATSP0"  // Detección automática de protocolo del vehículo
};

const size_t ELM327_INIT_COMMAND_COUNT =
    sizeof(ELM327_INIT_COMMANDS) / sizeof(ELM327_INIT_COMMANDS[0]);

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    return -1;
}

static bool contains_token_ci(const char *haystack, const char *needle)
{
    if (!haystack || !needle || needle[0] == '\0') {
        return false;
    }

    size_t needle_len = strlen(needle);
    for (const char *p = haystack; *p != '\0'; ++p) {
        size_t i = 0;
        while (i < needle_len && p[i] != '\0' &&
               toupper((unsigned char)p[i]) == toupper((unsigned char)needle[i])) {
            ++i;
        }
        if (i == needle_len) {
            return true;
        }
    }
    return false;
}

bool elm327_is_ok_response(const char *raw)
{
    if (!raw) {
        return false;
    }
    return contains_token_ci(raw, "OK");
}

static bool exchange_command(const elm327_link_t *link, const char *command,
                             char *response, size_t capacity)
{
    return link && link->exchange &&
           link->exchange(link->context, command, response, capacity) &&
           memchr(response, '\0', capacity) && strchr(response, '>');
}

bool elm327_initialize(const elm327_link_t *link)
{
    for (size_t i = 0; i < ELM327_INIT_COMMAND_COUNT; ++i) {
        char command[8];
        char raw[128] = {0};
        int written = snprintf(command, sizeof command, "%s\r", ELM327_INIT_COMMANDS[i]);
        if (written < 0 || (size_t)written >= sizeof command ||
            !exchange_command(link, command, raw, sizeof raw)) {
            return false;
        }

        // ATZ devuelve la identificación, mientras que los ajustes confirman con OK.
        bool accepted = i == 0 ? contains_token_ci(raw, "ELM327") : elm327_is_ok_response(raw);
        if (!accepted) {
            return false;
        }
    }
    return true;
}

static const struct {
    const char *id;
    const char *label;
} PROTOCOLS[] = {
    [ELM327_PROTOCOL_UNKNOWN] = {NULL, "?"},
    [ELM327_PROTOCOL_J1850_PWM] = {"sae-j1850-pwm", "PWM"},
    [ELM327_PROTOCOL_J1850_VPW] = {"sae-j1850-vpw", "VPW"},
    [ELM327_PROTOCOL_ISO9141_2] = {"iso9141-2", "9141"},
    [ELM327_PROTOCOL_ISO14230_4_KWP_5BAUD] = {"iso14230-4-kwp-5baud", "KWP5"},
    [ELM327_PROTOCOL_ISO14230_4_KWP_FAST] = {"iso14230-4-kwp-fast", "KWPF"},
    [ELM327_PROTOCOL_ISO15765_4_CAN_11_500] = {"iso15765-4-can-11-500", "CAN11"},
    [ELM327_PROTOCOL_ISO15765_4_CAN_29_500] = {"iso15765-4-can-29-500", "CAN29"},
    [ELM327_PROTOCOL_ISO15765_4_CAN_11_250] = {"iso15765-4-can-11-250", "CAN11"},
    [ELM327_PROTOCOL_ISO15765_4_CAN_29_250] = {"iso15765-4-can-29-250", "CAN29"},
    [ELM327_PROTOCOL_SAE_J1939] = {"sae-j1939", "J1939"},
    [ELM327_PROTOCOL_USER1_CAN] = {"user1-can", "USR1"},
    [ELM327_PROTOCOL_USER2_CAN] = {"user2-can", "USR2"},
};

elm327_protocol_t elm327_parse_protocol(const char *raw)
{
    if (!raw) {
        return ELM327_PROTOCOL_UNKNOWN;
    }
    // La respuesta es la última línea con contenido antes del prompt (puede haber eco).
    const char *line = raw;
    for (const char *p = raw; *p != '\0'; ++p) {
        if ((*p == '\r' || *p == '\n') && p[1] != '\0' && p[1] != '\r' && p[1] != '\n' &&
            p[1] != '>') {
            line = p + 1;
        }
    }
    while (*line == ' ') {
        ++line;
    }
    if (toupper((unsigned char)line[0]) == 'A') {
        ++line; // detectado en modo automático
    }
    int number = hex_value(line[0]);
    char next = line[number >= 0 ? 1 : 0];
    if (number <= 0 || number > ELM327_PROTOCOL_USER2_CAN ||
        !(next == '\0' || next == '\r' || next == '\n' || next == ' ' || next == '>')) {
        return ELM327_PROTOCOL_UNKNOWN;
    }
    return (elm327_protocol_t)number;
}

bool elm327_detect_protocol(const elm327_link_t *link, elm327_protocol_t *protocol)
{
    char raw[32] = {0};
    if (!protocol) {
        return false;
    }
    *protocol = ELM327_PROTOCOL_UNKNOWN;
    if (!exchange_command(link, "ATDPN\r", raw, sizeof raw)) {
        return false;
    }
    *protocol = elm327_parse_protocol(raw);
    return *protocol != ELM327_PROTOCOL_UNKNOWN;
}

const char *elm327_protocol_id(elm327_protocol_t protocol)
{
    return protocol <= ELM327_PROTOCOL_USER2_CAN ? PROTOCOLS[protocol].id : NULL;
}

const char *elm327_protocol_label(elm327_protocol_t protocol)
{
    return protocol <= ELM327_PROTOCOL_USER2_CAN ? PROTOCOLS[protocol].label : "?";
}

size_t elm327_request(void *context, uint8_t service, const uint8_t *data, size_t data_len,
                      uint8_t *response, size_t capacity)
{
    // Servicio + datos en hex, CR y NUL.
    char command[2 * (1 + OBD_MAX_REQUEST_DATA) + 2];
    // Cabe una respuesta multimarco de unos 100 bytes (DTC de varias ECU, VIN).
    char raw[256] = {0};
    size_t length;
    if (!response || capacity == 0 || data_len > OBD_MAX_REQUEST_DATA ||
        (data_len > 0 && !data)) {
        return 0;
    }
    // Toda solicitud al vehículo pasa por la política antes de enviarse.
    if (!obd_policy_authorize(service)) {
        return 0;
    }

    size_t pos = 0;
    pos += (size_t)snprintf(command, sizeof command, "%02X", (unsigned)service);
    for (size_t i = 0; i < data_len; ++i) {
        pos += (size_t)snprintf(command + pos, sizeof command - pos, "%02X", (unsigned)data[i]);
    }
    snprintf(command + pos, sizeof command - pos, "\r");

    if (!exchange_command(context, command, raw, sizeof raw) ||
        elm327_parse_hex_response(raw, response, capacity, &length) != ELM327_OK) {
        return 0;
    }
    return length;
}

elm327_status_t elm327_parse_hex_response(const char *raw,
                                          uint8_t *out_bytes,
                                          size_t max_bytes,
                                          size_t *out_len)
{
    if (!out_len) {
        return ELM327_ERR_FORMAT;
    }
    *out_len = 0;

    if (!raw || !out_bytes || max_bytes == 0) {
        return ELM327_ERR_FORMAT;
    }

    if (contains_token_ci(raw, "NO DATA")) {
        return ELM327_ERR_NO_DATA;
    }
    if (contains_token_ci(raw, "STOPPED")) {
        return ELM327_ERR_STOPPED;
    }
    if (contains_token_ci(raw, "UNABLE TO CONNECT")) {
        return ELM327_ERR_UNABLE_TO_CONNECT;
    }
    if (contains_token_ci(raw, "BUS INIT") || contains_token_ci(raw, "CAN ERROR") ||
        contains_token_ci(raw, "BUS ERROR") || contains_token_ci(raw, "DATA ERROR")) {
        return ELM327_ERR_BUS_ERROR;
    }
    if (strchr(raw, '?') != NULL) {
        return ELM327_ERR_UNKNOWN_CMD;
    }

    // Procesa línea por línea para omitir líneas informativas como "SEARCHING..."
    const char *p = raw;
    size_t count = 0;
    int pending_hi = -1;
    // CAN multimarco (ISO-TP) con ATH0: "014" (total de bytes en hex) y marcos "N:".
    long multiframe_total = -1;
    unsigned next_frame = 0;

    while (*p != '\0') {
        // Encontrar el final de la línea actual
        const char *line_start = p;
        while (*p != '\0' && *p != '\r' && *p != '\n') {
            ++p;
        }
        const char *line_end = p;
        while (*p == '\r' || *p == '\n') {
            ++p;
        }

        // Recortar espacios y prompts '>' al inicio y final
        while (line_start < line_end &&
               (isspace((unsigned char)*line_start) || *line_start == '>')) {
            ++line_start;
        }
        while (line_end > line_start &&
               (isspace((unsigned char)line_end[-1]) || line_end[-1] == '>')) {
            --line_end;
        }

        if (line_start == line_end) {
            continue;
        }

        // Omitir línea "SEARCHING..."
        size_t len = (size_t)(line_end - line_start);
        if (len >= 9 &&
            toupper((unsigned char)line_start[0]) == 'S' &&
            toupper((unsigned char)line_start[1]) == 'E' &&
            toupper((unsigned char)line_start[2]) == 'A') {
            continue;
        }

        if (len == 3 && count == 0 && multiframe_total < 0 && hex_value(line_start[0]) >= 0 &&
            hex_value(line_start[1]) >= 0 && hex_value(line_start[2]) >= 0) {
            multiframe_total = (hex_value(line_start[0]) << 8) |
                               (hex_value(line_start[1]) << 4) | hex_value(line_start[2]);
            if ((size_t)multiframe_total > max_bytes) {
                return ELM327_ERR_OVERFLOW;
            }
            continue;
        }
        if (len >= 2 && line_start[1] == ':') {
            // Marco numerado: exige la cabecera y la secuencia 0..F, 0..F...
            if (multiframe_total < 0 || hex_value(line_start[0]) != (int)(next_frame % 16)) {
                return ELM327_ERR_FORMAT;
            }
            ++next_frame;
            line_start += 2;
        } else if (multiframe_total >= 0) {
            return ELM327_ERR_FORMAT;
        }

        for (const char *c = line_start; c < line_end; ++c) {
            if (isspace((unsigned char)*c)) {
                if (pending_hi >= 0) {
                    return ELM327_ERR_FORMAT;
                }
                continue;
            }
            int nib = hex_value(*c);
            if (nib < 0) {
                return ELM327_ERR_FORMAT;
            }
            if (pending_hi < 0) {
                pending_hi = nib;
            } else if (multiframe_total >= 0 && count >= (size_t)multiframe_total) {
                pending_hi = -1; // relleno del último marco
            } else {
                if (count >= max_bytes) {
                    return ELM327_ERR_OVERFLOW;
                }
                out_bytes[count++] = (uint8_t)((pending_hi << 4) | nib);
                pending_hi = -1;
            }
        }

        if (pending_hi >= 0) {
            return ELM327_ERR_FORMAT;
        }
    }

    if (multiframe_total >= 0 && (next_frame == 0 || count < (size_t)multiframe_total)) {
        return ELM327_ERR_FORMAT;
    }
    if (count == 0) {
        return ELM327_ERR_EMPTY;
    }

    *out_len = count;
    return ELM327_OK;
}
