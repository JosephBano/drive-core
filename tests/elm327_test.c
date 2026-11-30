#include "elm327.h"
#include "obd.h"

#include <assert.h>
#include <math.h>
#include <string.h>

int main(void)
{
    uint8_t bytes[16];
    size_t len = 0;

    // Secuencia AT de inicialización disponible
    assert(ELM327_INIT_COMMAND_COUNT >= 5);
    assert(strcmp(ELM327_INIT_COMMANDS[0], "ATZ") == 0);
    assert(elm327_is_ok_response("ATE0\r\nOK\r\n>"));
    assert(!elm327_is_ok_response("ERROR\r\n>"));

    // Respuesta con espacios y prompt -> decodificación RPM end-to-end
    assert(elm327_parse_hex_response("41 0C 1A F8\r\n\r\n>", bytes, sizeof bytes, &len) ==
           ELM327_OK);
    assert(len == 4);
    double rpm = 0.0;
    assert(obd_decode(0x0C, bytes, len, &rpm));
    assert(fabs(rpm - 1726.0) < 0.001);

    // Respuesta compacta sin espacios (ATS0) con SEARCHING... previo
    assert(elm327_parse_hex_response("SEARCHING...\r\n410D34\r\n>", bytes, sizeof bytes, &len) ==
           ELM327_OK);
    assert(len == 3);
    double speed = 0.0;
    assert(obd_decode(0x0D, bytes, len, &speed));
    assert(fabs(speed - 52.0) < 0.001);

    // Errores típicos de adaptadores ELM327 / Vgate
    assert(elm327_parse_hex_response("NO DATA\r\n>", bytes, sizeof bytes, &len) ==
           ELM327_ERR_NO_DATA);
    assert(elm327_parse_hex_response("STOPPED\r\n>", bytes, sizeof bytes, &len) ==
           ELM327_ERR_STOPPED);
    assert(elm327_parse_hex_response("UNABLE TO CONNECT\r\n>", bytes, sizeof bytes, &len) ==
           ELM327_ERR_UNABLE_TO_CONNECT);
    assert(elm327_parse_hex_response("BUS INIT: ...ERROR\r\n>", bytes, sizeof bytes, &len) ==
           ELM327_ERR_BUS_ERROR);
    assert(elm327_parse_hex_response("?\r\n>", bytes, sizeof bytes, &len) ==
           ELM327_ERR_UNKNOWN_CMD);
    assert(elm327_parse_hex_response("  > ", bytes, sizeof bytes, &len) == ELM327_ERR_EMPTY);
    assert(elm327_parse_hex_response("41 0C 1", bytes, sizeof bytes, &len) == ELM327_ERR_FORMAT);
    assert(elm327_parse_hex_response("41 0C 1A F8", bytes, 2, &len) == ELM327_ERR_OVERFLOW);

    // Decodificación DTC servicio 03 formato ISO 9141 / KWP2000 (con padding 00 00)
    assert(elm327_parse_hex_response("43 01 18 03 00 00 00\r\n>", bytes, sizeof bytes, &len) ==
           ELM327_OK);
    char dtcs[4][6];
    int count = obd_decode_dtcs(bytes, len, dtcs, 4);
    assert(count == 2);
    assert(strcmp(dtcs[0], "P0118") == 0);
    assert(strcmp(dtcs[1], "P0300") == 0);

    // Decodificación DTC servicio 03 formato CAN (0x43 <count> ...)
    assert(elm327_parse_hex_response("43 02 41 23 C1 00\r\n>", bytes, sizeof bytes, &len) ==
           ELM327_OK);
    count = obd_decode_dtcs(bytes, len, dtcs, 4);
    assert(count == 2);
    assert(strcmp(dtcs[0], "C0123") == 0);
    assert(strcmp(dtcs[1], "U0100") == 0);

    // Simulador de DTCs
    len = obd_simulate_dtcs(16, bytes, sizeof bytes);
    assert(len == 3);
    count = obd_decode_dtcs(bytes, len, dtcs, 4);
    assert(count == 1);
    assert(strcmp(dtcs[0], "P0118") == 0);

    len = obd_simulate_dtcs(3, bytes, sizeof bytes);
    assert(len == 3);
    assert(obd_decode_dtcs(bytes, len, dtcs, 4) == 0);

    return 0;
}
