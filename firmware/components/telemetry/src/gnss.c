#include "gnss.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int hex_nibble(char c)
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

static bool verify_nmea_checksum(const char *sentence)
{
    if (!sentence || sentence[0] != '$') {
        return false;
    }

    unsigned char computed = 0;
    const char *p = sentence + 1;
    while (*p && *p != '*') {
        computed ^= (unsigned char)*p;
        ++p;
    }

    if (*p != '*' || p[1] == '\0' || p[2] == '\0') {
        return false;
    }

    int hi = hex_nibble(p[1]);
    int lo = hex_nibble(p[2]);
    if (hi < 0 || lo < 0) {
        return false;
    }

    unsigned char expected = (unsigned char)((hi << 4) | lo);
    return computed == expected;
}

static bool parse_nmea_coord(const char *field, char hemi, double *out)
{
    if (!field || field[0] == '\0' || !out) {
        return false;
    }

    char *end = NULL;
    double raw = strtod(field, &end);
    if (end == field || *end != '\0' || raw < 0.0) {
        return false;
    }

    int degrees = (int)(raw / 100.0);
    double minutes = raw - (double)degrees * 100.0;
    if (minutes < 0.0 || minutes >= 60.0) {
        return false;
    }

    double decimal = (double)degrees + minutes / 60.0;
    if (hemi == 'S' || hemi == 'W') {
        decimal = -decimal;
    } else if (hemi != 'N' && hemi != 'E') {
        return false;
    }

    *out = decimal;
    return true;
}

size_t gnss_simulate_rmc(unsigned step, char *buffer, size_t size)
{
    if (!buffer || size == 0) {
        return 0;
    }

    unsigned phase = step % 20;
    unsigned load = phase <= 10 ? phase : 20 - phase;
    double speed_knots = (6.0 * (double)load) / 1.852;

    // Recorrido reproducible simulado avanzando suavemente en latitud/longitud.
    double lat_min = 10.8000 + 0.0040 * (double)(step % 200);
    double lon_min = 28.0800 + 0.0025 * (double)(step % 200);

    unsigned sec = step % 60;
    unsigned min = (step / 60) % 60;
    unsigned hour = (12 + step / 3600) % 24;

    const int body_end = snprintf(
        buffer, size, "$GNRMC,%02u%02u%02u.00,A,00%07.4f,S,078%07.4f,W,%.2f,090.0,301126,,,A",
        hour, min, sec, lat_min, lon_min, speed_knots);
    if (body_end <= 0 || (size_t)body_end >= size) {
        return 0;
    }

    unsigned checksum = 0;
    for (int i = 1; i < body_end; ++i) {
        checksum ^= (unsigned char)buffer[i];
    }

    const size_t remaining = size - (size_t)body_end;
    const int suffix_len = snprintf(buffer + body_end, remaining, "*%02X", checksum);
    if (suffix_len <= 0 || (size_t)suffix_len >= remaining) {
        return 0;
    }
    return (size_t)body_end + (size_t)suffix_len;
}

bool gnss_parse_rmc(const char *sentence, gnss_fix_t *fix)
{
    if (!sentence || !fix || !verify_nmea_checksum(sentence)) {
        return false;
    }

    if (strncmp(sentence, "$GPRMC,", 7) != 0 && strncmp(sentence, "$GNRMC,", 7) != 0) {
        return false;
    }

    char copy[128];
    const char *star = strchr(sentence, '*');
    if (!star) {
        return false;
    }
    size_t body_len = (size_t)(star - sentence);
    if (body_len >= sizeof copy) {
        return false;
    }
    memcpy(copy, sentence, body_len);
    copy[body_len] = '\0';

    // Campos RMC: 0=id, 1=utc, 2=status, 3=lat, 4=N/S, 5=lon, 6=E/W, 7=speed_knots
    const char *fields[12];
    size_t count = 0;
    char *cursor = copy;
    while (count < 12) {
        fields[count++] = cursor;
        char *comma = strchr(cursor, ',');
        if (!comma) {
            break;
        }
        *comma = '\0';
        cursor = comma + 1;
    }

    if (count < 8 || fields[2][0] == '\0') {
        return false;
    }

    if (fields[2][0] != 'A') {
        fix->valid = false;
        fix->latitude = 0.0;
        fix->longitude = 0.0;
        fix->speed_kmh = 0.0;
        return true;
    }

    double lat = 0.0;
    double lon = 0.0;
    if (!parse_nmea_coord(fields[3], fields[4][0], &lat) ||
        !parse_nmea_coord(fields[5], fields[6][0], &lon)) {
        return false;
    }

    char *speed_end = NULL;
    double knots = strtod(fields[7], &speed_end);
    if (speed_end == fields[7] || *speed_end != '\0' || knots < 0.0) {
        return false;
    }

    fix->valid = true;
    fix->latitude = lat;
    fix->longitude = lon;
    fix->speed_kmh = knots * 1.852;
    return true;
}

gnss_fix_t gnss_simulate_fix(unsigned step)
{
    gnss_fix_t fix = {0};
    char nmea[128];
    if (gnss_simulate_rmc(step, nmea, sizeof nmea) == 0 || !gnss_parse_rmc(nmea, &fix)) {
        fix.valid = false;
    }
    return fix;
}
