#include "elm327_capture.h"

#include "elm327_reply.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

bool elm327_capture_init(elm327_capture_t *capture, const elm327_capture_io_t *io)
{
    if (!capture || !io || !io->exchange || !io->now_ms || !io->emit) {
        return false;
    }
    memset(capture, 0, sizeof *capture);
    capture->io = *io;
    capture->last_ms = io->now_ms(io->clock_context);
    capture->uptime_ms = capture->last_ms;
    return true;
}

static uint64_t uptime(elm327_capture_t *capture)
{
    const uint32_t now = capture->io.now_ms(capture->io.clock_context);
    capture->uptime_ms += (uint32_t)(now - capture->last_ms);
    capture->last_ms = now;
    return capture->uptime_ms;
}

static const char *status_text(const char *command, const char *response, bool ok)
{
    if (!ok) {
        return "no_response";
    }
    if (toupper((unsigned char)command[0]) == 'A' && toupper((unsigned char)command[1]) == 'T') {
        return strchr(response, '?') ? "unknown_command" : "ok";
    }
    uint32_t ecus[OBD_MAX_ECUS];
    size_t count;
    switch (elm327_reply_ecus(response, ecus, OBD_MAX_ECUS, &count)) {
    case ELM327_OK: return "ok";
    case ELM327_ERR_EMPTY: return "empty";
    case ELM327_ERR_NO_DATA: return "no_data";
    case ELM327_ERR_STOPPED: return "stopped";
    case ELM327_ERR_UNABLE_TO_CONNECT: return "unable_to_connect";
    case ELM327_ERR_BUS_ERROR: return "bus_error";
    case ELM327_ERR_UNKNOWN_CMD: return "unknown_command";
    case ELM327_ERR_FORMAT: return "format";
    case ELM327_ERR_OVERFLOW: return "overflow";
    case ELM327_ERR_LINK: return "no_response";
    }
    return "format";
}

// Añade text como contenido de una cadena JSON. Devuelve false si no cabe.
static bool append_escaped(char *line, size_t size, size_t *pos, const char *text, size_t length)
{
    for (size_t i = 0; i < length; ++i) {
        const unsigned char byte = (unsigned char)text[i];
        char piece[7];
        if (byte == '\r' || byte == '\n') {
            strcpy(piece, byte == '\r' ? "\\r" : "\\n");
        } else if (byte == '"' || byte == '\\') {
            snprintf(piece, sizeof piece, "\\%c", byte);
        } else if (byte < 0x20 || byte > 0x7E) {
            snprintf(piece, sizeof piece, "\\u%04X", (unsigned)byte);
        } else {
            snprintf(piece, sizeof piece, "%c", byte);
        }
        const size_t added = strlen(piece);
        if (*pos + added >= size) {
            return false;
        }
        memcpy(line + *pos, piece, added);
        *pos += added;
    }
    return true;
}

static void record(elm327_capture_t *capture, uint64_t sent_ms, uint64_t done_ms,
                   const char *command, const char *response, bool ok)
{
    char *line = capture->line;
    const size_t size = sizeof capture->line;
    static const char RX[] = "\",\"rx\":\"";
    char head[80];
    char tail[40];
    const int head_length =
        snprintf(head, sizeof head, "{\"uptime_ms\":%" PRIu64 ",\"latency_ms\":%" PRIu64 ",\"tx\":\"",
                 sent_ms, done_ms - sent_ms);
    const int tail_length = snprintf(tail, sizeof tail, "\",\"status\":\"%s\"}\n",
                                     status_text(command, response, ok));
    if (head_length < 0 || (size_t)head_length >= sizeof head || tail_length < 0 ||
        (size_t)tail_length >= sizeof tail) {
        return;
    }
    size_t pos = (size_t)head_length;
    memcpy(line, head, pos);
    if (!append_escaped(line, size, &pos, command, strcspn(command, "\r")) ||
        pos + sizeof RX > size) {
        return;
    }
    memcpy(line + pos, RX, sizeof RX - 1);
    pos += sizeof RX - 1;
    if (!append_escaped(line, size, &pos, response, strlen(response)) ||
        pos + (size_t)tail_length > size) {
        return;
    }
    memcpy(line + pos, tail, (size_t)tail_length);
    capture->io.emit(capture->io.emit_context, line, pos + (size_t)tail_length);
}

bool elm327_capture_exchange(void *context, const char *command, char *response,
                             size_t capacity, uint32_t timeout_ms)
{
    elm327_capture_t *capture = context;
    if (!capture || !capture->io.exchange) {
        return false;
    }
    const elm327_capture_io_t *io = &capture->io;
    const bool recordable = command && response && capacity > 0;
    if (recordable) {
        response[0] = '\0'; // un enlace caído puede no escribir nada
    }
    const uint64_t sent_ms = uptime(capture);
    const bool ok = io->exchange(io->exchange_context, command, response, capacity, timeout_ms);
    const uint64_t done_ms = uptime(capture);
    if (capture->enabled && recordable && memchr(response, '\0', capacity)) {
        record(capture, sent_ms, done_ms, command, response, ok);
    }
    return ok;
}
