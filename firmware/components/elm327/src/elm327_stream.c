#include "elm327_stream.h"

#include "elm327.h"
#include "elm327_reply.h"

#include <string.h>

// Tope de bytes viejos a descartar: un adaptador que no para de enviar no bloquea el lazo.
#define ELM327_STREAM_DRAIN_MAX 512

bool elm327_stream_exchange(void *context, const char *command, char *response,
                            size_t capacity, uint32_t timeout_ms)
{
    elm327_stream_t *stream = context;
    if (!stream || !stream->connect || !stream->write || !stream->read || !stream->now_ms ||
        !command || !response || capacity < 2) {
        return false;
    }
    response[0] = '\0';
    size_t command_length = strlen(command);
    // Un comando vacío, un CR suelto o solo espacios repite el anterior (docs/seguridad.md).
    if (!elm327_command_sendable(command) || !stream->connect(stream->context)) {
        return false;
    }

    // Restos de una respuesta que llegó tarde: no deben mezclarse con la siguiente.
    for (unsigned i = 0; i < ELM327_STREAM_DRAIN_MAX; ++i) {
        int byte = stream->read(stream->context, 0);
        if (byte == ELM327_STREAM_LOST) {
            return false;
        }
        if (byte < 0) {
            break;
        }
    }

    uint32_t start = stream->now_ms(stream->context);
    if (!stream->write(stream->context, (const uint8_t *)command, command_length)) {
        return false;
    }

    size_t total = 0;
    size_t pending = 0;
    for (;;) {
        uint32_t elapsed = stream->now_ms(stream->context) - start;
        if (elapsed >= timeout_ms) {
            return false;
        }
        int byte = stream->read(stream->context, timeout_ms - elapsed);
        if (byte == ELM327_STREAM_LOST) {
            return false;
        }
        if (byte < 0) {
            continue; // el bucle comprueba el plazo
        }
        if (byte == '\0') {
            continue; // algunos clones envían NUL antes del prompt
        }
        if (total + 1 >= capacity) {
            return false;
        }
        response[total++] = (char)byte;
        response[total] = '\0';
        if (byte == '>') {
            return true;
        }
        if (byte == '\r' && pending < ELM327_PENDING_MAX &&
            elm327_reply_pending(response) > pending) {
            ++pending;
            elapsed = stream->now_ms(stream->context) - start;
            if (timeout_ms < elapsed + ELM327_PENDING_EXTRA_MS) {
                timeout_ms = elapsed + ELM327_PENDING_EXTRA_MS;
            }
        }
    }
}
