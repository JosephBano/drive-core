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

// VIN de ejemplo del manual del ELM327 (no corresponde a un vehículo real).
static const char EXAMPLE_VIN[] = "1D4GP00R55B123456";

static void read_vin_from(const char *expected_command, const char *reply, obd_status_t expected,
                          const char *expected_vin)
{
    link_mock_t mock = {expected_command, reply, 0};
    elm327_link_t link = {mock_exchange, &mock};
    const obd_transport_t transport = {elm327_request, &link};
    char vin[OBD_VIN_LENGTH + 1] = "basura";
    assert(obd_read_vin(&transport, vin) == expected);
    assert(strcmp(vin, expected_vin) == 0);
    assert(mock.calls == 1);
}

static void check_vin(void)
{
    // CAN: multimarco con cabecera de 20 bytes (49 02 01 + 17 caracteres).
    read_vin_from("0902\r",
                  "014\r0: 49 02 01 31 44 34\r1: 47 50 30 30 52 35 35\r"
                  "2: 42 31 32 33 34 35 36\r\r>",
                  OBD_OK, EXAMPLE_VIN);

    // Línea K / KWP2000: 5 mensajes 49 02 <n> con 4 bytes; el primero rellena con 00.
    read_vin_from("0902\r",
                  "49 02 01 00 00 00 31\r49 02 02 44 34 47 50\r49 02 03 30 30 52 35\r"
                  "49 02 04 35 42 31 32\r49 02 05 33 34 35 36\r\r>",
                  OBD_OK, EXAMPLE_VIN);

    // Sin VIN: no es un error, el campo queda ausente.
    read_vin_from("0902\r", "NO DATA\r\r>", OBD_ERR_NO_RESPONSE, "");
    read_vin_from("0902\r", "7F 09 12\r\r>", OBD_ERR_NEGATIVE, "");

    // VIN inválido: 16 caracteres, letras prohibidas (I, O, Q) o mensajes desordenados.
    read_vin_from("0902\r", "49 02 01 31 44 34 47 50 30 30 52 35 35 42 31 32 33 34 35\r>",
                  OBD_ERR_MALFORMED, "");
    read_vin_from("0902\r",
                  "014\r0: 49 02 01 31 44 34\r1: 47 50 30 4F 52 35 35\r"
                  "2: 42 31 32 33 34 35 36\r\r>",
                  OBD_ERR_MALFORMED, "");
    read_vin_from("0902\r",
                  "49 02 01 00 00 00 31\r49 02 03 44 34 47 50\r49 02 02 30 30 52 35\r"
                  "49 02 04 35 42 31 32\r49 02 05 33 34 35 36\r\r>",
                  OBD_ERR_MALFORMED, "");

    // Análisis directo de la respuesta.
    char vin[OBD_VIN_LENGTH + 1];
    const uint8_t can[] = {0x49, 0x02, 0x01, '1', 'D', '4', 'G', 'P', '0', '0', 'R',
                           '5',  '5',  'B',  '1', '2', '3', '4', '5', '6'};
    assert(obd_parse_vin(can, sizeof can, vin) && strcmp(vin, EXAMPLE_VIN) == 0);
    assert(!obd_parse_vin(can, sizeof can - 1, vin) && vin[0] == '\0');
    const uint8_t wrong_pid[] = {0x49, 0x04, 0x01, '1', 'D', '4', 'G', 'P', '0', '0', 'R',
                                 '5',  '5',  'B',  '1', '2', '3', '4', '5', '6'};
    assert(!obd_parse_vin(wrong_pid, sizeof wrong_pid, vin));
    char lower[] = "1d4gp00r55b123456";
    const uint8_t *lower_bytes = (const uint8_t *)lower;
    uint8_t lowercase[20] = {0x49, 0x02, 0x01};
    memcpy(lowercase + 3, lower_bytes, 17);
    assert(!obd_parse_vin(lowercase, sizeof lowercase, vin));
    assert(!obd_parse_vin(NULL, 20, vin));
}

static void check_protocol(void)
{
    // ATDPN: "A" indica que se detectó en modo automático.
    assert(elm327_parse_protocol("A5\r\r>") == ELM327_PROTOCOL_ISO14230_4_KWP_FAST);
    assert(elm327_parse_protocol("6\r>") == ELM327_PROTOCOL_ISO15765_4_CAN_11_500);
    assert(elm327_parse_protocol("ATDPN\rA3\r>") == ELM327_PROTOCOL_ISO9141_2);
    assert(elm327_parse_protocol("AC\r>") == ELM327_PROTOCOL_USER2_CAN);
    assert(elm327_parse_protocol("A0\r>") == ELM327_PROTOCOL_UNKNOWN);
    assert(elm327_parse_protocol("?\r>") == ELM327_PROTOCOL_UNKNOWN);
    assert(elm327_parse_protocol("AD\r>") == ELM327_PROTOCOL_UNKNOWN);
    assert(elm327_parse_protocol(NULL) == ELM327_PROTOCOL_UNKNOWN);

    assert(strcmp(elm327_protocol_id(ELM327_PROTOCOL_ISO14230_4_KWP_FAST),
                  "iso14230-4-kwp-fast") == 0);
    assert(strcmp(elm327_protocol_id(ELM327_PROTOCOL_ISO15765_4_CAN_29_250),
                  "iso15765-4-can-29-250") == 0);
    assert(elm327_protocol_id(ELM327_PROTOCOL_UNKNOWN) == NULL);
    assert(strcmp(elm327_protocol_label(ELM327_PROTOCOL_ISO14230_4_KWP_FAST), "KWPF") == 0);
    assert(strcmp(elm327_protocol_label(ELM327_PROTOCOL_UNKNOWN), "?") == 0);
    // Todas las etiquetas caben en la línea OBD de la OLED (5 caracteres).
    for (int p = ELM327_PROTOCOL_UNKNOWN; p <= ELM327_PROTOCOL_USER2_CAN; ++p) {
        assert(strlen(elm327_protocol_label((elm327_protocol_t)p)) <= 5);
        assert(p == ELM327_PROTOCOL_UNKNOWN || elm327_protocol_id((elm327_protocol_t)p) != NULL);
    }

    // Consulta al adaptador.
    link_mock_t mock = {"ATDPN\r", "A5\r\r>", 0};
    elm327_link_t link = {mock_exchange, &mock};
    elm327_protocol_t protocol = ELM327_PROTOCOL_UNKNOWN;
    assert(elm327_detect_protocol(&link, &protocol));
    assert(protocol == ELM327_PROTOCOL_ISO14230_4_KWP_FAST && mock.calls == 1);

    link_mock_t undetected = {"ATDPN\r", "A0\r\r>", 0};
    elm327_link_t undetected_link = {mock_exchange, &undetected};
    assert(!elm327_detect_protocol(&undetected_link, &protocol));
    assert(protocol == ELM327_PROTOCOL_UNKNOWN);
}

int main(void)
{
    check_transport();
    check_vin();
    check_protocol();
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
