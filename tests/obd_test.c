#include "obd.h"

#include <assert.h>
#include <math.h>
#include <string.h>

static void check_protocols(void)
{
    assert(strcmp(obd_protocol_id(OBD_PROTOCOL_ISO14230_4_KWP_FAST), "iso14230-4-kwp-fast") == 0);
    assert(strcmp(obd_protocol_id(OBD_PROTOCOL_ISO15765_4_CAN_29_250),
                  "iso15765-4-can-29-250") == 0);
    assert(obd_protocol_id(OBD_PROTOCOL_UNKNOWN) == NULL);
    assert(obd_protocol_id((obd_protocol_t)-1) == NULL);
    assert(obd_protocol_id((obd_protocol_t)99) == NULL);

    assert(strcmp(obd_protocol_label(OBD_PROTOCOL_ISO14230_4_KWP_FAST), "KWPF") == 0);
    assert(strcmp(obd_protocol_label(OBD_PROTOCOL_UNKNOWN), "?") == 0);
    assert(strcmp(obd_protocol_label((obd_protocol_t)-1), "?") == 0);
    assert(strcmp(obd_protocol_label((obd_protocol_t)99), "?") == 0);

    assert(obd_protocol_from_id(NULL) == OBD_PROTOCOL_UNKNOWN);
    assert(obd_protocol_from_id("") == OBD_PROTOCOL_UNKNOWN);
    assert(obd_protocol_from_id("desconocido") == OBD_PROTOCOL_UNKNOWN);

    // Todas las etiquetas caben en la línea OBD de la OLED (5 caracteres) y cada ID vuelve.
    for (int p = OBD_PROTOCOL_UNKNOWN; p <= OBD_PROTOCOL_USER2_CAN; ++p) {
        obd_protocol_t proto = (obd_protocol_t)p;
        assert(strlen(obd_protocol_label(proto)) <= 5);
        const char *id = obd_protocol_id(proto);
        if (proto == OBD_PROTOCOL_UNKNOWN) {
            assert(id == NULL);
        } else {
            assert(id != NULL);
            assert(obd_protocol_from_id(id) == proto);
        }
    }
}

int main(void)
{
    check_protocols();
    const uint8_t pids[] = {0x0C, 0x0D, 0x05};
    const double expected[] = {1726, 52, 86};
    const uint8_t responses[][4] = {{0x41, 0x0C, 0x1A, 0xF8},
                                    {0x41, 0x0D, 52},
                                    {0x41, 0x05, 126}};
    const size_t lengths[] = {4, 3, 3};

    for (size_t i = 0; i < 3; ++i) {
        double value = 0;
        assert(obd_decode(pids[i], responses[i], lengths[i], &value));
        assert(fabs(value - expected[i]) < 0.001);
        assert(!obd_decode(pids[i], responses[i], lengths[i] - 1, &value));
        assert(!obd_decode(0xFF, responses[i], lengths[i], &value));
        assert(!obd_decode(pids[i], responses[i], lengths[i], NULL));
    }

    double value;
    const uint8_t negative[] = {0x7F, 1, 0x11};
    assert(!obd_decode(0x0D, negative, sizeof negative, &value));
    const uint8_t wrong_pid[] = {0x41, 0x05, 126};
    assert(!obd_decode(0x0D, wrong_pid, sizeof wrong_pid, &value));
    for (unsigned step = 0; step < 32; ++step) {
        double values[3];
        for (size_t i = 0; i < 3; ++i) {
            uint8_t request[] = {1, pids[i]};
            uint8_t response[4];
            size_t length = obd_simulate(step, request, response);
            assert(length == lengths[i]);
            assert(obd_decode(pids[i], response, length, &values[i]));
        }
        assert(values[0] >= 800 && values[0] <= 2800);
        assert(values[1] >= 0 && values[1] <= 65);
        assert(values[2] >= 70 && values[2] <= 95);
    }

    uint8_t response[4];
    const uint8_t unsupported[] = {1, 0xFF};
    const uint8_t wrong_service[] = {0x09, 0x0C};
    assert(obd_simulate(0, unsupported, response) == 0);
    assert(obd_simulate(0, wrong_service, response) == 0);
}
