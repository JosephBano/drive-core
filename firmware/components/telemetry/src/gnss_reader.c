#include "gnss_reader.h"

#include <string.h>

void gnss_reader_init(gnss_reader_t *reader, uint32_t max_age_ms)
{
    memset(reader, 0, sizeof *reader);
    reader->max_age_ms = max_age_ms;
}

// Olvida lo que caducó, para que no reviva cuando el reloj dé la vuelta.
static void expire(gnss_reader_t *reader, uint32_t now_ms)
{
    if (reader->has_data && now_ms - reader->data_at_ms > reader->max_age_ms) {
        reader->has_data = false;
    }
    if (reader->fix.valid && now_ms - reader->fix_at_ms > reader->max_age_ms) {
        reader->fix = (gnss_fix_t){0};
    }
}

static void finish_line(gnss_reader_t *reader, uint32_t now_ms)
{
    reader->line[reader->length] = '\0';
    if (!gnss_checksum_valid(reader->line)) {
        return;
    }
    reader->has_data = true;
    reader->data_at_ms = now_ms;
    gnss_fix_t fix;
    if (gnss_parse_rmc(reader->line, &fix)) {
        reader->fix = fix; // sin señal (estado V) no se conserva la anterior
        reader->fix_at_ms = now_ms;
    }
}

void gnss_reader_feed(gnss_reader_t *reader, const uint8_t *data, size_t length, uint32_t now_ms)
{
    expire(reader, now_ms);
    for (size_t i = 0; i < length; ++i) {
        const char c = (char)data[i];
        if (c == '$') {
            reader->length = 0; // una sentencia cortada no arrastra a la siguiente
        } else if (reader->length == 0) {
            continue;
        } else if (c == '\r' || c == '\n') {
            finish_line(reader, now_ms);
            reader->length = 0;
            continue;
        } else if (c == '\0' || reader->length == GNSS_LINE_MAX) {
            reader->length = 0; // ruido o demasiado larga: se espera al siguiente '$'
            continue;
        }
        reader->line[reader->length++] = c;
    }
}

gnss_state_t gnss_reader_get(gnss_reader_t *reader, uint32_t now_ms, gnss_fix_t *fix)
{
    expire(reader, now_ms);
    if (fix) {
        *fix = reader->fix;
    }
    return reader->fix.valid ? GNSS_FIX : reader->has_data ? GNSS_NO_FIX : GNSS_NO_DATA;
}

const char *gnss_state_name(gnss_state_t state)
{
    switch (state) {
    case GNSS_FIX:
        return "fix";
    case GNSS_NO_FIX:
        return "no_fix";
    case GNSS_NO_DATA:
        break;
    }
    return "no_data";
}
