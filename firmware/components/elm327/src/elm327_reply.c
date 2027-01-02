#include "elm327_reply.h"

#include <ctype.h>
#include <stdbool.h>
#include <string.h>

enum {
    KLINE_HEADER = 3,
    KLINE_MAX = KLINE_HEADER + 63 + 1, // KWP: hasta 63 bytes de datos en el byte de formato
    CAN_MAX = 8,
    SCANNER_ADDRESS = 0xF1,
    NEGATIVE_RESPONSE = 0x7F,
    NRC_RESPONSE_PENDING = 0x78
};

// Una línea de la respuesta: de quién es y sus datos, sin cabecera.
typedef struct {
    uint32_t ecu;
    bool can; // data empieza por el PCI de ISO-TP; si no, es un mensaje completo
    uint8_t data[KLINE_MAX];
    size_t length;
} frame_t;

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    c = (char)toupper((unsigned char)c);
    return c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

static bool starts_with_ci(const char *text, const char *end, const char *prefix)
{
    for (; *prefix; ++text, ++prefix) {
        if (text >= end || toupper((unsigned char)*text) != *prefix) {
            return false;
        }
    }
    return true;
}

static bool contains_ci(const char *text, const char *needle)
{
    const char *end = text + strlen(text);
    for (; text < end; ++text) {
        if (starts_with_ci(text, end, needle)) {
            return true;
        }
    }
    return false;
}

// Textos con los que el ELM327 informa un error en lugar de datos.
static elm327_status_t text_status(const char *raw)
{
    if (contains_ci(raw, "NO DATA")) {
        return ELM327_ERR_NO_DATA;
    }
    if (contains_ci(raw, "STOPPED")) {
        return ELM327_ERR_STOPPED;
    }
    if (contains_ci(raw, "UNABLE TO CONNECT")) {
        return ELM327_ERR_UNABLE_TO_CONNECT;
    }
    if ((contains_ci(raw, "BUS INIT") && contains_ci(raw, "ERROR")) ||
        contains_ci(raw, "CAN ERROR") || contains_ci(raw, "BUS ERROR") ||
        contains_ci(raw, "DATA ERROR")) {
        return ELM327_ERR_BUS_ERROR;
    }
    return strchr(raw, '?') ? ELM327_ERR_UNKNOWN_CMD : ELM327_OK;
}

// Quita la cabecera según la forma de la línea: un número impar de dígitos solo puede ser
// un identificador CAN de 11 bits (3 dígitos) seguido de bytes.
static bool parse_frame(const char *line, const char *end, frame_t *frame)
{
    uint8_t digits[2 * (KLINE_MAX)];
    size_t count = 0;
    for (; line < end; ++line) {
        if (*line == ' ' || *line == '\t') {
            continue;
        }
        int nibble = hex_value(*line);
        if (nibble < 0 || count == sizeof digits) {
            return false;
        }
        digits[count++] = (uint8_t)nibble;
    }

    size_t skip = count % 2 ? 3 : 0;
    if (count < skip) {
        return false;
    }
    uint8_t *data = frame->data;
    size_t length = (count - skip) / 2;
    for (size_t i = 0; i < length; ++i) {
        data[i] = (uint8_t)(digits[skip + 2 * i] << 4 | digits[skip + 2 * i + 1]);
    }

    size_t header;
    size_t trailer = 0;
    if (skip > 0) {
        frame->ecu = (uint32_t)digits[0] << 8 | (uint32_t)digits[1] << 4 | digits[2];
        frame->can = true;
        header = 0;
        if (frame->ecu < 0x7E8 || frame->ecu > 0x7EF) {
            return false;
        }
    } else if (length >= 4 && data[0] == 0x18 && data[1] == 0xDA && data[2] == SCANNER_ADDRESS) {
        frame->ecu = 0x18DAF100u | data[3];
        frame->can = true;
        header = 4;
    } else {
        bool kwp = length >= 4 && (data[0] & 0x80) && data[1] == SCANNER_ADDRESS &&
                   (data[0] & 0x3Fu) == length - KLINE_HEADER - 1;
        bool legacy = length >= 4 && (data[0] == 0x48 || data[0] == 0x41) && data[1] == 0x6B;
        if (!kwp && !legacy) {
            return false;
        }
        frame->ecu = data[2];
        frame->can = false;
        header = KLINE_HEADER;
        trailer = 1; // suma o CRC, que ya comprobó el adaptador
    }
    if (length <= header + trailer || (frame->can && length - header > CAN_MAX)) {
        return false;
    }
    frame->length = length - header - trailer;
    memmove(data, data + header, frame->length);
    return true;
}

// Siguiente línea con datos. ELM327_ERR_EMPTY al terminar.
static elm327_status_t next_frame(const char **cursor, frame_t *frame)
{
    while (**cursor != '\0') {
        const char *line = *cursor + strspn(*cursor, "\r\n> \t");
        const char *end = line + strcspn(line, "\r\n>");
        *cursor = end;
        if (line == end || starts_with_ci(line, end, "SEARCHING") ||
            starts_with_ci(line, end, "BUS INIT")) {
            continue;
        }
        return parse_frame(line, end, frame) ? ELM327_OK : ELM327_ERR_FORMAT;
    }
    return ELM327_ERR_EMPTY;
}

elm327_status_t elm327_reply_ecus(const char *raw, uint32_t *ecus, size_t max, size_t *count)
{
    if (!count) {
        return ELM327_ERR_FORMAT;
    }
    *count = 0;
    if (!raw || !ecus) {
        return ELM327_ERR_FORMAT;
    }
    elm327_status_t status = text_status(raw);
    frame_t frame;
    size_t found = 0;
    while (status == ELM327_OK && (status = next_frame(&raw, &frame)) == ELM327_OK) {
        // Inserción en orden, sin repetir.
        size_t at = 0;
        while (at < found && ecus[at] < frame.ecu) {
            ++at;
        }
        if (at < found && ecus[at] == frame.ecu) {
            continue;
        }
        if (found == max) {
            return ELM327_ERR_OVERFLOW;
        }
        memmove(ecus + at + 1, ecus + at, (found - at) * sizeof *ecus);
        ecus[at] = frame.ecu;
        ++found;
    }
    if (status != ELM327_ERR_EMPTY || found == 0) {
        return status;
    }
    *count = found;
    return ELM327_OK;
}

// Mensaje que se va ensamblando.
typedef struct {
    uint8_t *out;
    size_t capacity;
    size_t length;
    size_t total; // ISO-TP: bytes del multimarco en curso (0 = ninguno)
    unsigned next; // ISO-TP: número del siguiente marco
} message_t;

static elm327_status_t append(message_t *message, const uint8_t *data, size_t length)
{
    if (length > message->capacity - message->length) {
        return ELM327_ERR_OVERFLOW;
    }
    memcpy(message->out + message->length, data, length);
    message->length += length;
    return ELM327_OK;
}

static elm327_status_t append_can(message_t *message, const frame_t *frame)
{
    const uint8_t *data = frame->data;
    unsigned type = data[0] >> 4;
    if (type == 2) { // marco consecutivo
        if (message->total == 0 || (data[0] & 0x0Fu) != message->next % 16) {
            return ELM327_ERR_FORMAT;
        }
        ++message->next;
        size_t left = message->total - message->length;
        size_t length = left < CAN_MAX - 1 ? left : CAN_MAX - 1;
        if (frame->length - 1 < length) {
            return ELM327_ERR_FORMAT; // cortado: solo el último puede traer menos de 7 bytes
        }
        elm327_status_t status = append(message, data + 1, length);
        if (message->length == message->total) {
            message->total = 0;
        }
        return status;
    }
    if (type > 1 || message->length > 0) {
        return ELM327_ERR_FORMAT; // PCI desconocido, o un segundo mensaje de la misma ECU
    }
    if (type == 0) { // mensaje de un solo marco
        size_t length = data[0] & 0x0Fu;
        return length == 0 || length > frame->length - 1 ? ELM327_ERR_FORMAT
                                                         : append(message, data + 1, length);
    }
    // Primer marco: 12 bits de longitud y 6 bytes de datos.
    if (frame->length != CAN_MAX) {
        return ELM327_ERR_FORMAT;
    }
    size_t total = (size_t)(data[0] & 0x0Fu) << 8 | data[1];
    if (total <= CAN_MAX - 2) {
        return ELM327_ERR_FORMAT;
    }
    if (total > message->capacity) {
        return ELM327_ERR_OVERFLOW;
    }
    message->total = total;
    message->next = 1;
    return append(message, data + 2, CAN_MAX - 2);
}

elm327_status_t elm327_reply_from(const char *raw, uint32_t ecu, uint8_t *out, size_t capacity,
                                  size_t *length)
{
    if (!length) {
        return ELM327_ERR_FORMAT;
    }
    *length = 0;
    if (!raw || !out) {
        return ELM327_ERR_FORMAT;
    }
    message_t message = {.out = out, .capacity = capacity};
    frame_t frame;
    elm327_status_t status = text_status(raw);
    while (status == ELM327_OK && (status = next_frame(&raw, &frame)) == ELM327_OK) {
        if (frame.ecu != ecu) {
            continue;
        }
        if (message.total == 0 && message.length == 3 && out[0] == NEGATIVE_RESPONSE &&
            out[2] == NRC_RESPONSE_PENDING) {
            message.length = 0;
        }
        status = frame.can ? append_can(&message, &frame)
                           : append(&message, frame.data, frame.length);
    }
    if (status != ELM327_ERR_EMPTY) {
        return status;
    }
    if (message.total > 0) {
        return ELM327_ERR_FORMAT; // multimarco incompleto
    }
    if (message.length == 0) {
        return ELM327_ERR_EMPTY;
    }
    *length = message.length;
    return ELM327_OK;
}

size_t elm327_reply_pending(const char *raw)
{
    size_t count = 0;
    frame_t frame;
    while (raw && next_frame(&raw, &frame) == ELM327_OK) {
        const size_t start = frame.can ? 1 : 0; // tras el PCI
        if (frame.length >= start + 3 && (!frame.can || frame.data[0] == 3) &&
            (frame.can || frame.length == 3) && frame.data[start] == NEGATIVE_RESPONSE &&
            frame.data[start + 2] == NRC_RESPONSE_PENDING) {
            ++count;
        }
    }
    return count;
}
