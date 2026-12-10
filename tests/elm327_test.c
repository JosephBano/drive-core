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
    uint32_t timeout_ms; // último tiempo de espera pedido
} link_mock_t;

static bool mock_exchange(void *context, const char *command, char *response, size_t capacity,
                          uint32_t timeout_ms)
{
    link_mock_t *mock = context;
    assert(strlen(command) >= 2 && command[0] != '\r'); // nunca un CR suelto: repetiría el último comando
    ++mock->calls;
    mock->timeout_ms = timeout_ms;
    if (!mock->reply) {
        assert(mock->expected == NULL); // un servicio bloqueado nunca debe llegar aquí
        return false;
    }
    assert(strcmp(command, mock->expected) == 0);
    int written = snprintf(response, capacity, "%s", mock->reply);
    return written >= 0 && (size_t)written < capacity;
}

static void check_request_command(uint8_t service, const uint8_t *data, size_t data_len,
                                  const char *expected, const char *reply, size_t reply_len)
{
    link_mock_t mock = {expected, reply, 0, 0};
    elm327_link_t link = ELM327_LINK(mock_exchange, &mock);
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
    link_mock_t negative = {"01A6\r", "7F 01 12\r>", 0, 0};
    elm327_link_t negative_link = ELM327_LINK(mock_exchange, &negative);
    const obd_transport_t transport = {elm327_request, &negative_link};
    const uint8_t odometer = 0xA6;
    uint8_t response[8];
    size_t length = 0;
    assert(obd_request(&transport, 0x01, &odometer, 1, response, sizeof response, &length) ==
           OBD_ERR_NEGATIVE);
    assert(length == 3 && response[2] == 0x12);

    // Demasiados datos para una trama: no se envía.
    const uint8_t too_long[OBD_MAX_REQUEST_DATA + 1] = {0};
    link_mock_t untouched = {NULL, NULL, 0, 0};
    elm327_link_t untouched_link = ELM327_LINK(mock_exchange, &untouched);
    assert(elm327_request(&untouched_link, 0x01, too_long, sizeof too_long, response,
                          sizeof response) == 0);
    assert(untouched.calls == 0);
}

// Ningún servicio bloqueado (en particular 04, borrar DTC) llega al exchange del ELM327,
// ni a través de obd_request ni llamando al transporte directamente.
static void check_blocked_services(void)
{
    link_mock_t mock = {NULL, NULL, 0, 0};
    elm327_link_t link = ELM327_LINK(mock_exchange, &mock);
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
    link_mock_t mock = {expected_command, reply, 0, 0};
    elm327_link_t link = ELM327_LINK(mock_exchange, &mock);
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
    link_mock_t mock = {"ATDPN\r", "A5\r\r>", 0, 0};
    elm327_link_t link = ELM327_LINK(mock_exchange, &mock);
    elm327_protocol_t protocol = ELM327_PROTOCOL_UNKNOWN;
    assert(elm327_detect_protocol(&link, &protocol));
    assert(protocol == ELM327_PROTOCOL_ISO14230_4_KWP_FAST && mock.calls == 1);

    link_mock_t undetected = {"ATDPN\r", "A0\r\r>", 0, 0};
    elm327_link_t undetected_link = ELM327_LINK(mock_exchange, &undetected);
    assert(!elm327_detect_protocol(&undetected_link, &protocol));
    assert(protocol == ELM327_PROTOCOL_UNKNOWN);
}

// Enlace con guion: una respuesta por comando, en orden. reply NULL = el enlace falla.
typedef struct {
    const char *command;
    const char *reply;
    uint32_t timeout_ms; // tiempo de espera esperado (0 = no comprobar)
} step_t;

typedef struct {
    const step_t *steps;
    size_t count;
    size_t next;
} script_t;

static bool script_exchange(void *context, const char *command, char *response, size_t capacity,
                            uint32_t timeout_ms)
{
    script_t *script = context;
    assert(strlen(command) >= 2 && command[0] != '\r');
    assert(script->next < script->count);
    const step_t *step = &script->steps[script->next++];
    assert(strcmp(command, step->command) == 0);
    assert(step->timeout_ms == 0 || step->timeout_ms == timeout_ms);
    if (!step->reply) {
        return false;
    }
    int written = snprintf(response, capacity, "%s", step->reply);
    return written >= 0 && (size_t)written < capacity;
}

#define SCRIPT(name, ...)                                                                      \
    const step_t name##_steps[] = {__VA_ARGS__};                                               \
    script_t name = {name##_steps, sizeof name##_steps / sizeof name##_steps[0], 0};           \
    elm327_link_t name##_link = ELM327_LINK(script_exchange, &name)

static void check_initialize(void)
{
    // Recién encendido responde "?" al primer ATZ (visto en el Aveo); el segundo funciona.
    SCRIPT(retry,
           {"ATZ\r", "ATZ\r?\r\r>", ELM327_TIMEOUT_RESET_MS},
           {"ATZ\r", "ATZ\r\r\rELM327 v2.3\r\r>", ELM327_TIMEOUT_RESET_MS},
           {"ATE0\r", "ATE0\rOK\r\r>", ELM327_TIMEOUT_AT_MS},
           {"ATL0\r", "OK\r\r>", ELM327_TIMEOUT_AT_MS},
           {"ATS0\r", "OK\r\r>", ELM327_TIMEOUT_AT_MS},
           {"ATH0\r", "OK\r\r>", ELM327_TIMEOUT_AT_MS});
    retry_link.searching = true;
    retry_link.last_status = ELM327_ERR_NO_DATA;
    assert(elm327_initialize(&retry_link));
    assert(retry.next == retry.count);
    assert(!retry_link.searching && !retry_link.link_failed);
    assert(retry_link.last_status == ELM327_OK);

    // El enlace no responde una vez: también cuenta como intento.
    SCRIPT(silent, {"ATZ\r", NULL, 0}, {"ATZ\r", "ELM327 v2.3\r>", 0}, {"ATE0\r", "OK\r>", 0},
           {"ATL0\r", "OK\r>", 0}, {"ATS0\r", "OK\r>", 0}, {"ATH0\r", "OK\r>", 0});
    assert(elm327_initialize(&silent_link));

    // Tras ELM327_RESET_ATTEMPTS respuestas inválidas se rinde sin seguir con los ajustes.
    SCRIPT(broken, {"ATZ\r", "?\r>", 0}, {"ATZ\r", "?\r>", 0}, {"ATZ\r", "?\r>", 0});
    assert(ELM327_RESET_ATTEMPTS == 3);
    assert(!elm327_initialize(&broken_link));
    assert(broken.next == broken.count);

    // Sin enlace: falla y lo marca.
    SCRIPT(down, {"ATZ\r", NULL, 0}, {"ATZ\r", NULL, 0}, {"ATZ\r", NULL, 0});
    assert(!elm327_initialize(&down_link));
    assert(down_link.link_failed);
}

static void check_select_protocol(void)
{
    // Sin protocolo aprendido: búsqueda automática.
    SCRIPT(automatic, {"ATSP0\r", "OK\r\r>", ELM327_TIMEOUT_AT_MS});
    assert(elm327_select_protocol(&automatic_link, ELM327_PROTOCOL_UNKNOWN, false));
    assert(automatic_link.searching);

    // Aprendido: ATSPA5 prueba primero el 5 y, si falla, el adaptador busca solo.
    SCRIPT(prefer, {"ATSPA5\r", "OK\r\r>", 0});
    assert(elm327_select_protocol(&prefer_link, ELM327_PROTOCOL_ISO14230_4_KWP_FAST, false));
    // Forzado (sin búsqueda), para pruebas en banco.
    SCRIPT(force, {"ATSPC\r", "OK\r\r>", 0});
    assert(elm327_select_protocol(&force_link, ELM327_PROTOCOL_USER2_CAN, true));
    SCRIPT(rejected, {"ATSP6\r", "?\r\r>", 0});
    assert(!elm327_select_protocol(&rejected_link, ELM327_PROTOCOL_ISO15765_4_CAN_11_500, true));
    assert(!rejected_link.searching);

    // La primera solicitud tras elegir protocolo espera más (búsqueda + init de KWP);
    // mientras el bus no responda sigue esperando más; luego, el tiempo normal.
    uint8_t response[8];
    const uint8_t rpm = 0x0C;
    SCRIPT(first,
           {"ATSP0\r", "OK\r>", 0},
           {"010C\r", "SEARCHING...\rUNABLE TO CONNECT\r\r>", ELM327_TIMEOUT_SEARCH_MS},
           {"010C\r", "BUS INIT: ...OK\r410C0C62\r\r>", ELM327_TIMEOUT_SEARCH_MS},
           {"010C\r", "NO DATA\r\r>", ELM327_TIMEOUT_OBD_MS},
           {"010C\r", NULL, ELM327_TIMEOUT_OBD_MS});
    assert(elm327_select_protocol(&first_link, ELM327_PROTOCOL_UNKNOWN, false));
    assert(elm327_request(&first_link, 0x01, &rpm, 1, response, sizeof response) == 0);
    assert(first_link.last_status == ELM327_ERR_UNABLE_TO_CONNECT && first_link.searching);
    assert(elm327_request(&first_link, 0x01, &rpm, 1, response, sizeof response) == 4);
    assert(first_link.last_status == ELM327_OK && !first_link.searching);
    assert(elm327_request(&first_link, 0x01, &rpm, 1, response, sizeof response) == 0);
    assert(first_link.last_status == ELM327_ERR_NO_DATA && !first_link.link_failed);
    assert(elm327_request(&first_link, 0x01, &rpm, 1, response, sizeof response) == 0);
    assert(first_link.last_status == ELM327_ERR_LINK && first_link.link_failed);
    assert(first.next == first.count);
}

static void check_bus_init_and_voltage(void)
{
    uint8_t bytes[8];
    size_t len = 0;
    // Con ATSP3/4/5 el ELM327 informa la inicialización del bus antes de los datos.
    assert(elm327_parse_hex_response("BUS INIT: ...OK\r410C1AF8\r\r>", bytes, sizeof bytes,
                                     &len) == ELM327_OK);
    assert(len == 4 && bytes[0] == 0x41);
    assert(elm327_parse_hex_response("SEARCHING...\rBUS INIT: OK\r41 0D 34\r>", bytes,
                                     sizeof bytes, &len) == ELM327_OK);
    assert(len == 3);
    assert(elm327_parse_hex_response("BUS INIT: ...ERROR\r\r>", bytes, sizeof bytes, &len) ==
           ELM327_ERR_BUS_ERROR);
    assert(elm327_parse_hex_response("BUS INIT: ...OK\r\r>", bytes, sizeof bytes, &len) ==
           ELM327_ERR_EMPTY);
    assert(elm327_parse_hex_response("bus init: ...ok\r\r>", bytes, sizeof bytes, &len) ==
           ELM327_ERR_EMPTY);

    // Comandos que se pueden enviar: empiezan por un carácter visible y llevan CR.
    assert(elm327_command_sendable("ATRV\r"));
    const char *unsendable[] = {"", "\r", " \r", "\t\r", " ATRV\r", "ATRV", "\x7F\r"};
    for (size_t i = 0; i < sizeof unsendable / sizeof unsendable[0]; ++i) {
        assert(!elm327_command_sendable(unsendable[i]));
    }
    assert(!elm327_command_sendable(NULL));

    double volts = 0.0;
    link_mock_t battery = {"ATRV\r", "11.8V\r\r>", 0, 0};
    elm327_link_t battery_link = ELM327_LINK(mock_exchange, &battery);
    assert(elm327_read_voltage(&battery_link, &volts) && fabs(volts - 11.8) < 1e-9);
    assert(battery.timeout_ms == ELM327_TIMEOUT_AT_MS);
    link_mock_t echoed = {"ATRV\r", "ATRV\r13.15V\r\r>", 0, 0};
    elm327_link_t echoed_link = ELM327_LINK(mock_exchange, &echoed);
    assert(elm327_read_voltage(&echoed_link, &volts) && fabs(volts - 13.15) < 1e-9);
    link_mock_t spaced = {"ATRV\r", " 13.2V\r\r>", 0, 0};
    elm327_link_t spaced_link = ELM327_LINK(mock_exchange, &spaced);
    assert(elm327_read_voltage(&spaced_link, &volts) && fabs(volts - 13.2) < 1e-9);
    // Respuestas que llenan el búfer (48 bytes) y acaban en un número o en espacios: no se
    // lee más allá del terminador (lo detecta AddressSanitizer).
    const char *full[] = {">\r                                         12.4",
                          ">\r                                             "};
    for (size_t i = 0; i < sizeof full / sizeof full[0]; ++i) {
        assert(strlen(full[i]) == 47);
        link_mock_t edge = {"ATRV\r", full[i], 0, 0};
        elm327_link_t edge_link = ELM327_LINK(mock_exchange, &edge);
        assert(!elm327_read_voltage(&edge_link, &volts));
    }
    // Espacios alrededor de la V, como acepta el catálogo (ascii_number).
    const char *loose[] = {"12.4 V\r\r>", "12.4V \r\r>", "12.4 v \r>"};
    for (size_t i = 0; i < sizeof loose / sizeof loose[0]; ++i) {
        link_mock_t ok = {"ATRV\r", loose[i], 0, 0};
        elm327_link_t ok_link = ELM327_LINK(mock_exchange, &ok);
        assert(elm327_read_voltage(&ok_link, &volts) && fabs(volts - 12.4) < 1e-9);
    }
    const char *invalid[] = {"?\r>", "V\r>", " \r>", "12.3\r>", "-1.0V\r>", "99.0V\r>", "1x.2V\r>"};
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        link_mock_t bad = {"ATRV\r", invalid[i], 0, 0};
        elm327_link_t bad_link = ELM327_LINK(mock_exchange, &bad);
        assert(!elm327_read_voltage(&bad_link, &volts));
    }
}

int main(void)
{
    check_initialize();
    check_select_protocol();
    check_bus_init_and_voltage();
    check_transport();
    check_vin();
    check_protocol();
    check_multiframe();
    check_blocked_services();

    uint8_t bytes[16];
    size_t len = 0;

    // Secuencia AT de inicialización disponible
    assert(ELM327_INIT_COMMAND_COUNT == 5);
    assert(strcmp(ELM327_INIT_COMMANDS[0], "ATZ") == 0);
    for (size_t i = 0; i < ELM327_INIT_COMMAND_COUNT; ++i) {
        assert(strncmp(ELM327_INIT_COMMANDS[i], "ATSP", 4) != 0); // el protocolo va aparte
    }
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
