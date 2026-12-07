#include "elm327.h"
#include "obd.h"
#include "obd_policy.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

// Enlace falso: espera un comando concreto (o ninguno) y devuelve una respuesta fija.
typedef struct {
    const char *expected;
    const char *reply;
    unsigned calls;
} link_mock_t;

static bool mock_exchange(void *context, const char *command, char *response, size_t capacity)
{
    link_mock_t *mock = context;
    ++mock->calls;
    assert(mock->expected != NULL); // un servicio bloqueado nunca debe llegar aquí
    assert(strcmp(command, mock->expected) == 0);
    int written = snprintf(response, capacity, "%s", mock->reply);
    return written >= 0 && (size_t)written < capacity;
}

static void check_request_command(uint8_t service, const uint8_t *data, size_t data_len,
                                  const char *expected, const char *reply, size_t reply_len)
{
    link_mock_t mock = {expected, reply, 0};
    elm327_link_t link = {mock_exchange, &mock};
    uint8_t response[16];
    assert(elm327_request(&link, service, data, data_len, response, sizeof response) ==
           reply_len);
    assert(mock.calls == 1);
}

static void check_transport(void)
{
    const uint8_t rpm = 0x0C;
    const uint8_t vin = 0x02;
    check_request_command(0x01, &rpm, 1, "010C\r", "41 0C 1A F8\r>", 4);
    check_request_command(0x03, NULL, 0, "03\r", "43 01 18 00 00 00 00\r>", 7);
    check_request_command(0x09, &vin, 1, "0902\r", "49 02 01 00\r>", 4);
    check_request_command(0x01, &rpm, 1, "010C\r", "NO DATA\r>", 0);

    // La respuesta negativa llega intacta a obd_request, que la clasifica.
    link_mock_t negative = {"01A6\r", "7F 01 12\r>", 0};
    elm327_link_t negative_link = {mock_exchange, &negative};
    const obd_transport_t transport = {elm327_request, &negative_link};
    const uint8_t odometer = 0xA6;
    uint8_t response[8];
    size_t length = 0;
    assert(obd_request(&transport, 0x01, &odometer, 1, response, sizeof response, &length) ==
           OBD_ERR_NEGATIVE);
    assert(length == 3 && response[2] == 0x12);

    // Demasiados datos para una trama: no se envía.
    const uint8_t too_long[OBD_MAX_REQUEST_DATA + 1] = {0};
    link_mock_t untouched = {NULL, NULL, 0};
    elm327_link_t untouched_link = {mock_exchange, &untouched};
    assert(elm327_request(&untouched_link, 0x01, too_long, sizeof too_long, response,
                          sizeof response) == 0);
    assert(untouched.calls == 0);
}

// Ningún servicio bloqueado (en particular 04, borrar DTC) llega al exchange del ELM327,
// ni a través de obd_request ni llamando al transporte directamente.
static void check_blocked_services(void)
{
    link_mock_t mock = {NULL, NULL, 0};
    elm327_link_t link = {mock_exchange, &mock};
    const obd_transport_t transport = {elm327_request, &link};
    uint8_t response[8];
    size_t length;

    assert(obd_request(&transport, 0x04, NULL, 0, response, sizeof response, &length) ==
           OBD_ERR_REJECTED);
    assert(elm327_request(&link, 0x04, NULL, 0, response, sizeof response) == 0);

    for (unsigned service = 0; service < 256; ++service) {
        if (obd_service_allowed((uint8_t)service)) {
            continue;
        }
        assert(obd_request(&transport, (uint8_t)service, NULL, 0, response, sizeof response,
                           &length) == OBD_ERR_REJECTED);
        assert(elm327_request(&link, (uint8_t)service, NULL, 0, response, sizeof response) == 0);
    }
    assert(mock.calls == 0);
}

// CAN multimarco con ATH0: línea con el total de bytes (3 dígitos hex) y luego
// marcos numerados "N:". El relleno del último marco se descarta.
static void check_multiframe(void)
{
    uint8_t bytes[32];
    size_t len = 0;
    char dtcs[8][6];

    assert(elm327_parse_hex_response("00A\r0:430401180300\r1:01330171000000\r\r>", bytes,
                                     sizeof bytes, &len) == ELM327_OK);
    assert(len == 10 && bytes[0] == 0x43 && bytes[9] == 0x71);
    assert(obd_decode_dtcs(bytes, len, dtcs, 8) == 4);
    assert(strcmp(dtcs[3], "P0171") == 0);

    // Con espacios (ATS1) y SEARCHING previo; VIN de 20 bytes en tres marcos.
    assert(elm327_parse_hex_response("SEARCHING...\r014 \r0: 49 02 01 31 44 34 \r"
                                     "1: 47 50 30 30 52 35 35 \r2: 42 31 32 33 34 35 36 \r\r>",
                                     bytes, sizeof bytes, &len) == ELM327_OK);
    assert(len == 20 && bytes[0] == 0x49 && bytes[19] == 0x36);

    // Marco fuera de secuencia, marco sin cabecera, cabecera sin marcos o con menos
    // bytes de los anunciados: formato inválido.
    assert(elm327_parse_hex_response("00A\r0:430401180300\r2:01330171000000\r>", bytes,
                                     sizeof bytes, &len) == ELM327_ERR_FORMAT);
    assert(elm327_parse_hex_response("0:430401180300\r>", bytes, sizeof bytes, &len) ==
           ELM327_ERR_FORMAT);
    assert(elm327_parse_hex_response("00A\r>", bytes, sizeof bytes, &len) == ELM327_ERR_FORMAT);
    assert(elm327_parse_hex_response("014\r0:490201314434\r1:47503030523535\r>", bytes,
                                     sizeof bytes, &len) == ELM327_ERR_FORMAT);
    assert(elm327_parse_hex_response("00A\r0:430401180300\r1:01330171000000\r>", bytes, 8,
                                     &len) == ELM327_ERR_OVERFLOW);

    // Más de 16 marcos: la numeración vuelve a 0 después de F.
    char raw[512];
    size_t pos = (size_t)snprintf(raw, sizeof raw, "074\r0:%s\r", "490201000000");
    for (unsigned frame = 1; frame <= 16; ++frame) {
        pos += (size_t)snprintf(raw + pos, sizeof raw - pos, "%X:%02X000000000000\r",
                                frame % 16, frame);
    }
    snprintf(raw + pos, sizeof raw - pos, ">");
    uint8_t big[128];
    assert(elm327_parse_hex_response(raw, big, sizeof big, &len) == ELM327_OK);
    assert(len == 0x74 && big[6] == 0x01 && big[13] == 0x02 && big[111] == 0x10);
}

int main(void)
{
    check_transport();
    check_multiframe();
    check_blocked_services();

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
    assert(len == 7);
    count = obd_decode_dtcs(bytes, len, dtcs, 4);
    assert(count == 3);
    assert(strcmp(dtcs[0], "P0118") == 0);

    len = obd_simulate_dtcs(3, bytes, sizeof bytes);
    assert(len == 7);
    assert(obd_decode_dtcs(bytes, len, dtcs, 4) == 0);

    return 0;
}
