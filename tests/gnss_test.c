#include "gnss.h"

#include <assert.h>
#include <math.h>
#include <string.h>

int main(void)
{
    gnss_fix_t fix;

    // Trama válida $GPRMC en hemisferio Norte/Oeste
    const char *valid_rmc =
        "$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A";
    assert(gnss_parse_rmc(valid_rmc, &fix));
    assert(fix.valid);
    assert(fabs(fix.latitude - 48.1173) < 0.001);
    assert(fabs(fix.longitude - 11.516667) < 0.001);
    assert(fabs(fix.speed_kmh - (22.4 * 1.852)) < 0.01);

    // Checksum incorrecto debe rechazarse
    const char *bad_checksum =
        "$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6B";
    assert(!gnss_parse_rmc(bad_checksum, &fix));

    // Sentencia no RMC debe rechazarse
    const char *wrong_sentence = "$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M*47";
    assert(!gnss_parse_rmc(wrong_sentence, &fix));

    // Sin fix (estado V) se parsea pero marca valid=false
    const char *void_rmc = "$GNRMC,120000.00,V,,,,,,,301126,,,N*67";
    assert(gnss_parse_rmc(void_rmc, &fix));
    assert(!fix.valid);

    // Recorrido simulado de extremo a extremo
    for (unsigned step = 0; step < 32; ++step) {
        char sentence[128];
        size_t len = gnss_simulate_rmc(step, sentence, sizeof sentence);
        assert(len > 20 && sentence[0] == '$');
        assert(gnss_parse_rmc(sentence, &fix));
        assert(fix.valid);
        assert(fix.latitude < 0.0 && fix.latitude > -1.0);
        assert(fix.longitude < -78.0 && fix.longitude > -79.0);
        assert(fix.speed_kmh >= 0.0 && fix.speed_kmh <= 61.0);
    }

    return 0;
}
