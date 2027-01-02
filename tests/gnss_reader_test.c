// Pruebas del lector de sentencias NMEA (issue #44): trozos, ruido, estado y caducidad.

#include "gnss_reader.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define MAX_AGE 5000
#define FIX_LINE "$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A\r\n"
#define VOID_LINE "$GNRMC,120000.00,V,,,,,,,301126,,,N*67\r\n"
#define GGA_LINE "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47\r\n"

static gnss_reader_t reader;

static void feed(const char *text, uint32_t now_ms)
{
    gnss_reader_feed(&reader, (const uint8_t *)text, strlen(text), now_ms);
}

static gnss_state_t state_at(uint32_t now_ms)
{
    gnss_fix_t fix = {.valid = true, .latitude = 1};
    const gnss_state_t state = gnss_reader_get(&reader, now_ms, &fix);
    assert(fix.valid == (state == GNSS_FIX));
    assert(fix.valid ? fabs(fix.latitude - 48.1173) < 0.001 : fix.latitude == 0);
    assert(gnss_reader_get(&reader, now_ms, NULL) == state);
    return state;
}

// La sentencia llega partida en cualquier punto, byte a byte o varias juntas.
static void check_chunks(void)
{
    const size_t length = strlen(FIX_LINE);
    for (size_t cut = 0; cut <= length; ++cut) {
        gnss_reader_init(&reader, MAX_AGE);
        gnss_reader_feed(&reader, (const uint8_t *)FIX_LINE, cut, 100);
        gnss_reader_feed(&reader, (const uint8_t *)FIX_LINE + cut, length - cut, 200);
        assert(state_at(200) == GNSS_FIX);
    }
    gnss_reader_init(&reader, MAX_AGE);
    for (size_t i = 0; i < length; ++i) {
        assert(state_at(100) == (i + 1 < length ? GNSS_NO_DATA : GNSS_FIX));
        gnss_reader_feed(&reader, (const uint8_t *)FIX_LINE + i, 1, 100);
    }
    gnss_reader_init(&reader, MAX_AGE);
    feed(GGA_LINE VOID_LINE FIX_LINE GGA_LINE, 100);
    assert(state_at(100) == GNSS_FIX);
}

static void check_noise(void)
{
    gnss_reader_init(&reader, MAX_AGE);
    // Empieza a mitad de una sentencia, otra queda cortada y la siguiente se entiende.
    feed("038,N,01131.000,E*6A\r\n$GPRMC,1235", 100);
    assert(state_at(100) == GNSS_NO_DATA);
    feed(FIX_LINE, 100);
    assert(state_at(100) == GNSS_FIX);

    // Checksum incorrecto, ausente o incompleto: no cuenta ni como datos.
    gnss_reader_init(&reader, MAX_AGE);
    feed("$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6B\r\n", 100);
    feed("$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W\r\n", 100);
    feed("$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6\r\n", 100);
    feed("\r\n\r\n$\r\n", 100);
    assert(state_at(100) == GNSS_NO_DATA);

    // Otra velocidad del puerto: bytes sin sentido, con NUL y '$'.
    uint8_t garbage[1024];
    for (size_t i = 0; i < sizeof garbage; ++i) {
        garbage[i] = (uint8_t)(i * 37 + (i >> 3));
    }
    gnss_reader_feed(&reader, garbage, sizeof garbage, 100);
    assert(state_at(100) == GNSS_NO_DATA);

    // Línea demasiado larga, aunque su checksum sea correcto.
    char body[2 * GNSS_LINE_MAX];
    memset(body, 'A', sizeof body - 1);
    body[sizeof body - 1] = '\0'; // 239 veces 'A': el XOR es 'A' (41)
    char line[sizeof body + 8];
    snprintf(line, sizeof line, "$%s*41\r\n", body);
    feed(line, 100);
    assert(state_at(100) == GNSS_NO_DATA);
    feed(FIX_LINE, 100);
    assert(state_at(100) == GNSS_FIX);
}

static void check_states(void)
{
    gnss_reader_init(&reader, MAX_AGE);
    assert(state_at(0) == GNSS_NO_DATA);
    feed(VOID_LINE, 1000);
    assert(state_at(1000) == GNSS_NO_FIX);
    feed(FIX_LINE, 2000);
    assert(state_at(2000 + MAX_AGE) == GNSS_FIX);

    // Pierde la señal: el receptor lo dice y la posición se retira de inmediato.
    feed(VOID_LINE, 3000);
    assert(state_at(3000) == GNSS_NO_FIX);

    // Siguen llegando sentencias, pero ninguna con posición.
    feed(FIX_LINE, 4000);
    feed(GGA_LINE, 4000 + MAX_AGE);
    assert(state_at(4000 + MAX_AGE) == GNSS_FIX);
    assert(state_at(4001 + MAX_AGE) == GNSS_NO_FIX);

    // Se desconecta el módulo.
    assert(state_at(4001 + 2 * MAX_AGE) == GNSS_NO_DATA);
    assert(strcmp(gnss_state_name(GNSS_NO_DATA), "no_data") == 0);
    assert(strcmp(gnss_state_name(GNSS_NO_FIX), "no_fix") == 0);
    assert(strcmp(gnss_state_name(GNSS_FIX), "fix") == 0);
}

// El reloj de 32 bits da la vuelta cada 49,7 días.
static void check_clock_wrap(void)
{
    gnss_reader_init(&reader, MAX_AGE);
    feed(FIX_LINE, UINT32_MAX - 999);
    assert(state_at(1000) == GNSS_FIX);
    assert(state_at(MAX_AGE) == GNSS_NO_DATA);
    assert(state_at(UINT32_MAX - 999) == GNSS_NO_DATA); // lo caducado no revive
}

int main(void)
{
    check_chunks();
    check_noise();
    check_states();
    check_clock_wrap();
    return 0;
}
