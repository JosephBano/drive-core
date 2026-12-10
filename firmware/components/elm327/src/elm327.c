#include "elm327.h"
#include "elm327_reply.h"
#include "obd.h"
#include "obd_policy.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *const ELM327_INIT_COMMANDS[] = {
    "ATZ",   // Reinicio del adaptador
    "ATE0",  // Desactivar eco de comandos
    "ATL0",  // Desactivar saltos de línea extra
    "ATS0",  // Desactivar espacios entre bytes hex
    "ATH1"   // Mostrar cabeceras: indican qué ECU responde (elm327_reply)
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

bool elm327_command_sendable(const char *command)
{
    return command && command[0] > ' ' && command[0] < 0x7F && strchr(command, '\r');
}

static bool exchange_command(elm327_link_t *link, const char *command, char *response,
                             size_t capacity, uint32_t timeout_ms)
{
    if (!link || !link->exchange || !elm327_command_sendable(command)) {
        return false;
    }
    bool ok = link->exchange(link->context, command, response, capacity, timeout_ms) &&
              memchr(response, '\0', capacity) && strchr(response, '>');
    if (!ok) {
        link->link_failed = true;
    }
    return ok;
}

bool elm327_initialize(elm327_link_t *link)
{
    if (!link) {
        return false;
    }
    link->searching = false;
    link->last_status = ELM327_OK;

    bool reset = false;
    for (unsigned attempt = 0; attempt < ELM327_RESET_ATTEMPTS && !reset; ++attempt) {
        char raw[128] = {0};
        reset = exchange_command(link, "ATZ\r", raw, sizeof raw, ELM327_TIMEOUT_RESET_MS) &&
                contains_token_ci(raw, "ELM327");
    }
    if (!reset) {
        return false;
    }
    link->link_failed = false;

    for (size_t i = 1; i < ELM327_INIT_COMMAND_COUNT; ++i) {
        char command[8];
        char raw[128] = {0};
        int written = snprintf(command, sizeof command, "%s\r", ELM327_INIT_COMMANDS[i]);
        if (written < 0 || (size_t)written >= sizeof command ||
            !exchange_command(link, command, raw, sizeof raw, ELM327_TIMEOUT_AT_MS) ||
            !elm327_is_ok_response(raw)) {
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

bool elm327_detect_protocol(elm327_link_t *link, elm327_protocol_t *protocol)
{
    char raw[32] = {0};
    if (!protocol) {
        return false;
    }
    *protocol = ELM327_PROTOCOL_UNKNOWN;
    if (!exchange_command(link, "ATDPN\r", raw, sizeof raw, ELM327_TIMEOUT_AT_MS)) {
        return false;
    }
    *protocol = elm327_parse_protocol(raw);
    return *protocol != ELM327_PROTOCOL_UNKNOWN;
}

const char *elm327_protocol_id(elm327_protocol_t protocol)
{
    return (unsigned)protocol <= ELM327_PROTOCOL_USER2_CAN ? PROTOCOLS[protocol].id : NULL;
}

const char *elm327_protocol_label(elm327_protocol_t protocol)
{
    return (unsigned)protocol <= ELM327_PROTOCOL_USER2_CAN ? PROTOCOLS[protocol].label : "?";
}

elm327_protocol_t elm327_protocol_from_id(const char *id)
{
    for (int p = ELM327_PROTOCOL_UNKNOWN + 1; id && p <= ELM327_PROTOCOL_USER2_CAN; ++p) {
        if (strcmp(PROTOCOLS[p].id, id) == 0) {
            return (elm327_protocol_t)p;
        }
    }
    return ELM327_PROTOCOL_UNKNOWN;
}

bool elm327_select_protocol(elm327_link_t *link, elm327_protocol_t protocol, bool force)
{
    char command[12];
    char raw[64] = {0};
    if (!link || (unsigned)protocol > ELM327_PROTOCOL_USER2_CAN ||
        (force && protocol == ELM327_PROTOCOL_UNKNOWN)) {
        return false;
    }
    if (protocol == ELM327_PROTOCOL_UNKNOWN) {
        snprintf(command, sizeof command, "ATSP0\r");
    } else {
        snprintf(command, sizeof command, "ATSP%s%X\r", force ? "" : "A", (unsigned)protocol);
    }
    if (!exchange_command(link, command, raw, sizeof raw, ELM327_TIMEOUT_AT_MS) ||
        !elm327_is_ok_response(raw)) {
        return false;
    }
    link->searching = true;
    return true;
}

bool elm327_read_voltage(elm327_link_t *link, double *volts)
{
    char raw[48] = {0};
    if (!volts || !exchange_command(link, "ATRV\r", raw, sizeof raw, ELM327_TIMEOUT_AT_MS)) {
        return false;
    }
    // Busca la línea "12.3V" (puede venir precedida por el eco del comando).
    for (const char *line = raw; *line != '\0';) {
        line += strspn(line, " ");
        char *end = NULL;
        double value = strtod(line, &end);
        // Admite espacios alrededor de la V ("12.4 V", "12.4V "), como el catálogo.
        const char *unit = end + strspn(end, " ");
        bool has_unit = *unit == 'V' || *unit == 'v';
        // Sin unidad, `unit` puede ser el terminador: no se avanza más allá.
        const char *after = has_unit ? unit + 1 + strspn(unit + 1, " ") : unit;
        if (end != line && isdigit((unsigned char)*line) && has_unit &&
            (*after == '\r' || *after == '\n' || *after == '\0' || *after == '>') &&
            value >= 0.0 && value <= 40.0) {
            *volts = value;
            return true;
        }
        line += strcspn(line, "\r\n");
        line += strspn(line, "\r\n");
    }
    return false;
}

// Envía la solicitud y deja la respuesta en link->raw. Las ECU que respondieron, en orden;
// 0 si falló (el motivo queda en link->last_status).
static size_t send_request(elm327_link_t *link, uint8_t service, const uint8_t *data,
                           size_t data_len, uint32_t ecus[OBD_MAX_ECUS])
{
    // Servicio + datos en hex, CR y NUL.
    char command[2 * (1 + OBD_MAX_REQUEST_DATA) + 2];
    if (!link || data_len > OBD_MAX_REQUEST_DATA || (data_len > 0 && !data)) {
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

    uint32_t timeout = link->searching ? ELM327_TIMEOUT_SEARCH_MS : ELM327_TIMEOUT_OBD_MS;
    memset(link->raw, 0, sizeof link->raw);
    if (!exchange_command(link, command, link->raw, sizeof link->raw, timeout)) {
        link->last_status = ELM327_ERR_LINK;
        return 0;
    }
    size_t count = 0;
    link->last_status = elm327_reply_ecus(link->raw, ecus, OBD_MAX_ECUS, &count);
    // El protocolo queda establecido en cuanto el bus responde (datos o NO DATA).
    if (link->last_status == ELM327_OK || link->last_status == ELM327_ERR_NO_DATA) {
        link->searching = false;
    }
    return count;
}

size_t elm327_request(void *context, uint8_t service, const uint8_t *data, size_t data_len,
                      uint8_t *response, size_t capacity)
{
    elm327_link_t *link = context;
    uint32_t ecus[OBD_MAX_ECUS];
    if (!response || capacity == 0) {
        return 0;
    }
    size_t count = send_request(link, service, data, data_len, ecus);
    size_t length = 0;
    // La primera positiva; si ninguna lo es, se vuelve a la primera.
    for (size_t i = 0; i <= count && count > 0; ++i) {
        link->last_status =
            elm327_reply_from(link->raw, ecus[i % count], response, capacity, &length);
        if (link->last_status != ELM327_OK) {
            return 0;
        }
        if (i == count || response[0] != OBD_NEGATIVE_RESPONSE) {
            break;
        }
    }
    return length;
}

size_t elm327_request_all(void *context, uint8_t service, const uint8_t *data, size_t data_len,
                          uint8_t *buffer, size_t capacity, obd_reply_t *replies,
                          size_t max_replies)
{
    elm327_link_t *link = context;
    uint32_t ecus[OBD_MAX_ECUS];
    if (!buffer || !replies) {
        return 0;
    }
    size_t count = send_request(link, service, data, data_len, ecus);
    size_t used = 0;
    if (count > max_replies) {
        link->last_status = ELM327_ERR_OVERFLOW;
        return 0;
    }
    for (size_t i = 0; i < count; ++i) {
        size_t length = 0;
        link->last_status =
            elm327_reply_from(link->raw, ecus[i], buffer + used, capacity - used, &length);
        if (link->last_status != ELM327_OK) {
            return 0;
        }
        replies[i] = (obd_reply_t){ecus[i], used, length};
        used += length;
    }
    return count;
}

obd_transport_t elm327_transport(elm327_link_t *link)
{
    const obd_transport_t transport = {
        .request = elm327_request, .context = link, .request_all = elm327_request_all};
    return transport;
}
