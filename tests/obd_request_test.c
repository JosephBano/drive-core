// Pruebas de obd_request (M0.2, issue #6): política, respuestas negativas y truncadas.

#include "obd.h"
#include "obd_policy.h"

#include <assert.h>
#include <string.h>

// Transporte falso: registra la solicitud y devuelve una respuesta fija.
typedef struct {
    unsigned calls;
    uint8_t service;
    uint8_t data[8];
    size_t data_len;
    const uint8_t *reply;
    size_t reply_len; // puede exceder la capacidad para simular un transporte defectuoso
} mock_t;

static size_t mock_request(void *context, uint8_t service, const uint8_t *data, size_t data_len,
                           uint8_t *response, size_t capacity)
{
    mock_t *mock = context;
    ++mock->calls;
    mock->service = service;
    mock->data_len = data_len;
    if (data_len > 0) {
        memcpy(mock->data, data, data_len);
    }
    if (mock->reply_len > 0) {
        memcpy(response, mock->reply, mock->reply_len < capacity ? mock->reply_len : capacity);
    }
    return mock->reply_len;
}

static obd_status_t run(mock_t *mock, uint8_t service, const uint8_t *data, size_t data_len,
                        uint8_t *response, size_t capacity, size_t *length)
{
    const obd_transport_t transport = {.request = mock_request, .context = mock};
    return obd_request(&transport, service, data, data_len, response, capacity, length);
}

static void check_allowed(void)
{
    const uint8_t reply[] = {0x41, 0x0C, 0x1A, 0xF8};
    mock_t mock = {.reply = reply, .reply_len = sizeof reply};
    const uint8_t pid = 0x0C;
    uint8_t response[8];
    size_t length = 99;

    assert(run(&mock, 0x01, &pid, 1, response, sizeof response, &length) == OBD_OK);
    assert(mock.calls == 1 && mock.service == 0x01);
    assert(mock.data_len == 1 && mock.data[0] == 0x0C);
    assert(length == sizeof reply && memcmp(response, reply, length) == 0);

    // Servicio sin datos (03).
    const uint8_t dtcs[] = {0x43, 0x01, 0x18};
    mock_t dtc_mock = {.reply = dtcs, .reply_len = sizeof dtcs};
    assert(run(&dtc_mock, 0x03, NULL, 0, response, sizeof response, &length) == OBD_OK);
    assert(dtc_mock.service == 0x03 && dtc_mock.data_len == 0 && length == 3);
}

static void check_blocked_never_reaches_transport(void)
{
    const uint8_t reply[] = {0x44};
    uint8_t response[8];
    size_t length = 99;

    for (unsigned service = 0; service < 256; ++service) {
        if (obd_service_allowed((uint8_t)service)) {
            continue;
        }
        mock_t mock = {.reply = reply, .reply_len = sizeof reply};
        unsigned long rejected = obd_policy_rejected_count();
        assert(run(&mock, (uint8_t)service, NULL, 0, response, sizeof response, &length) ==
               OBD_ERR_REJECTED);
        assert(mock.calls == 0);
        assert(length == 0);
        assert(obd_policy_rejected_count() == rejected + 1);
    }
}

static void check_negative_response(void)
{
    const uint8_t reply[] = {0x7F, 0x01, 0x12}; // subFunctionNotSupported
    mock_t mock = {.reply = reply, .reply_len = sizeof reply};
    const uint8_t pid = 0xA6;
    uint8_t response[8];
    size_t length = 0;

    assert(run(&mock, 0x01, &pid, 1, response, sizeof response, &length) == OBD_ERR_NEGATIVE);
    assert(length == 3 && response[2] == 0x12);

    // Respuesta negativa de otro servicio: no corresponde a la solicitud.
    const uint8_t other[] = {0x7F, 0x09, 0x11};
    mock_t other_mock = {.reply = other, .reply_len = sizeof other};
    assert(run(&other_mock, 0x01, &pid, 1, response, sizeof response, &length) ==
           OBD_ERR_MALFORMED);
    assert(length == 0);
}

static void check_bad_responses(void)
{
    const uint8_t pid = 0x0C;
    uint8_t response[4];
    size_t length = 99;

    // Sin respuesta.
    mock_t silent = {.reply = NULL, .reply_len = 0};
    assert(run(&silent, 0x01, &pid, 1, response, sizeof response, &length) ==
           OBD_ERR_NO_RESPONSE);
    assert(length == 0);

    // Respuesta negativa truncada (falta el NRC).
    const uint8_t short_negative[] = {0x7F, 0x01};
    mock_t truncated = {.reply = short_negative, .reply_len = sizeof short_negative};
    assert(run(&truncated, 0x01, &pid, 1, response, sizeof response, &length) ==
           OBD_ERR_MALFORMED);

    // El transporte afirma más bytes de los que caben.
    const uint8_t long_reply[] = {0x41, 0x0C, 0x1A, 0xF8, 0x00};
    mock_t overflow = {.reply = long_reply, .reply_len = sizeof long_reply};
    assert(run(&overflow, 0x01, &pid, 1, response, sizeof response, &length) ==
           OBD_ERR_MALFORMED);

    // Servicio de respuesta equivocado.
    const uint8_t wrong_sid[] = {0x42, 0x0C, 0x1A};
    mock_t wrong = {.reply = wrong_sid, .reply_len = sizeof wrong_sid};
    assert(run(&wrong, 0x01, &pid, 1, response, sizeof response, &length) ==
           OBD_ERR_MALFORMED);
    assert(length == 0);
}

static void check_request_pid(void)
{
    uint8_t response[4];
    size_t length = 0;

    const uint8_t ok[] = {0x41, 0x0D, 0x34};
    mock_t mock = {.reply = ok, .reply_len = sizeof ok};
    const obd_transport_t transport = {.request = mock_request, .context = &mock};
    assert(obd_request_pid(&transport, 0x0D, response, sizeof response, &length) == OBD_OK);
    assert(mock.service == 0x01 && mock.data_len == 1 && mock.data[0] == 0x0D);
    assert(length == 3);

    // Truncada: falta el eco del PID.
    const uint8_t no_pid[] = {0x41};
    mock_t truncated = {.reply = no_pid, .reply_len = sizeof no_pid};
    const obd_transport_t truncated_transport = {.request = mock_request, .context = &truncated};
    assert(obd_request_pid(&truncated_transport, 0x0D, response, sizeof response, &length) ==
           OBD_ERR_MALFORMED);

    // Eco de otro PID.
    const uint8_t other_pid[] = {0x41, 0x05, 0x7E};
    mock_t other = {.reply = other_pid, .reply_len = sizeof other_pid};
    const obd_transport_t other_transport = {.request = mock_request, .context = &other};
    assert(obd_request_pid(&other_transport, 0x0D, response, sizeof response, &length) ==
           OBD_ERR_MALFORMED);
}

// Transporte de varias ECU: devuelve respuestas fijas.
typedef struct {
    const uint8_t *bytes;
    size_t length;
    const obd_reply_t *replies;
    size_t count;
    unsigned calls;
} many_t;

static size_t many_request(void *context, uint8_t service, const uint8_t *data, size_t data_len,
                           uint8_t *buffer, size_t capacity, obd_reply_t *replies,
                           size_t max_replies)
{
    many_t *many = context;
    (void)service;
    (void)data;
    (void)data_len;
    ++many->calls;
    assert(many->length <= capacity && many->count <= max_replies);
    memcpy(buffer, many->bytes, many->length);
    memcpy(replies, many->replies, many->count * sizeof *replies);
    return many->count;
}

static void check_request_all(void)
{
    uint8_t buffer[32];
    obd_reply_t replies[OBD_MAX_ECUS];
    size_t count = 99;

    // Se quedan las positivas.
    const uint8_t bytes[] = {0x43, 0x00, 0x7F, 0x03, 0x11, 0x43, 0x01, 0x01, 0x33};
    const obd_reply_t three[] = {{0x7E8, 0, 2}, {0x7E9, 2, 3}, {0x7EA, 5, 4}};
    many_t many = {bytes, sizeof bytes, three, 3, 0};
    const obd_transport_t transport = {
        .request = mock_request, .context = &many, .request_all = many_request};
    assert(obd_request_all(&transport, 0x03, NULL, 0, buffer, sizeof buffer, replies, &count) ==
           OBD_OK);
    assert(count == 2 && replies[0].ecu == 0x7E8 && replies[1].ecu == 0x7EA);
    assert(replies[1].offset == 5 && replies[1].length == 4);

    // Todas negativas: se informan todas.
    const uint8_t refused[] = {0x7F, 0x0A, 0x11, 0x7F, 0x0A, 0x12};
    const obd_reply_t two[] = {{0x7E8, 0, 3}, {0x7E9, 3, 3}};
    many = (many_t){refused, sizeof refused, two, 2, 0};
    assert(obd_request_all(&transport, 0x0A, NULL, 0, buffer, sizeof buffer, replies, &count) ==
           OBD_ERR_NEGATIVE);
    assert(count == 2 && replies[1].ecu == 0x7E9);

    // Una que no corresponde invalida la lectura entera.
    const uint8_t wrong[] = {0x43, 0x00, 0x47, 0x00};
    const obd_reply_t pair[] = {{0x7E8, 0, 2}, {0x7E9, 2, 2}};
    many = (many_t){wrong, sizeof wrong, pair, 2, 0};
    assert(obd_request_all(&transport, 0x03, NULL, 0, buffer, sizeof buffer, replies, &count) ==
           OBD_ERR_MALFORMED);
    assert(count == 0);

    // Nadie respondió.
    many = (many_t){wrong, 0, pair, 0, 0};
    assert(obd_request_all(&transport, 0x03, NULL, 0, buffer, sizeof buffer, replies, &count) ==
           OBD_ERR_NO_RESPONSE);

    // La política se aplica antes de enviar.
    many.calls = 0;
    assert(obd_request_all(&transport, 0x04, NULL, 0, buffer, sizeof buffer, replies, &count) ==
           OBD_ERR_REJECTED);
    assert(many.calls == 0);

    // Un transporte que no distingue ECU: una sola respuesta.
    mock_t mock = {.reply = bytes, .reply_len = 2};
    const obd_transport_t single = {.request = mock_request, .context = &mock};
    assert(obd_request_all(&single, 0x03, NULL, 0, buffer, sizeof buffer, replies, &count) ==
           OBD_OK);
    assert(count == 1 && replies[0].ecu == 0 && replies[0].offset == 0 && replies[0].length == 2);
    mock_t overflow = {.reply = bytes, .reply_len = sizeof bytes};
    const obd_transport_t bad = {.request = mock_request, .context = &overflow};
    assert(obd_request_all(&bad, 0x03, NULL, 0, buffer, 4, replies, &count) ==
           OBD_ERR_MALFORMED);

    assert(obd_request_all(&single, 0x03, NULL, 0, buffer, 0, replies, &count) ==
           OBD_ERR_ARGUMENT);
    assert(obd_request_all(&single, 0x03, NULL, 0, buffer, sizeof buffer, NULL, &count) ==
           OBD_ERR_ARGUMENT);
    assert(obd_request_all(NULL, 0x03, NULL, 0, buffer, sizeof buffer, replies, &count) ==
           OBD_ERR_ARGUMENT);
}

static void check_arguments(void)
{
    const uint8_t reply[] = {0x41, 0x0C, 0x1A, 0xF8};
    mock_t mock = {.reply = reply, .reply_len = sizeof reply};
    const obd_transport_t transport = {.request = mock_request, .context = &mock};
    const obd_transport_t empty = {.request = NULL, .context = NULL};
    const uint8_t data[OBD_MAX_REQUEST_DATA + 1] = {0};
    uint8_t response[4];
    size_t length;

    assert(obd_request(NULL, 0x01, data, 1, response, sizeof response, &length) ==
           OBD_ERR_ARGUMENT);
    assert(obd_request(&empty, 0x01, data, 1, response, sizeof response, &length) ==
           OBD_ERR_ARGUMENT);
    assert(obd_request(&transport, 0x01, NULL, 1, response, sizeof response, &length) ==
           OBD_ERR_ARGUMENT);
    assert(obd_request(&transport, 0x01, data, sizeof data, response, sizeof response,
                       &length) == OBD_ERR_ARGUMENT);
    assert(obd_request(&transport, 0x01, data, 1, NULL, sizeof response, &length) ==
           OBD_ERR_ARGUMENT);
    assert(obd_request(&transport, 0x01, data, 1, response, 0, &length) == OBD_ERR_ARGUMENT);
    assert(obd_request(&transport, 0x01, data, 1, response, sizeof response, NULL) ==
           OBD_ERR_ARGUMENT);
    assert(mock.calls == 0);
}

static void check_simulated(void)
{
    unsigned step = 16;
    const obd_transport_t transport = {.request = obd_simulated_request, .context = &step};
    uint8_t response[8];
    size_t length = 0;
    double rpm = 0.0;

    assert(obd_request_pid(&transport, 0x0C, response, sizeof response, &length) == OBD_OK);
    assert(obd_decode(0x0C, response, length, &rpm) && rpm == 1600.0);

    char dtcs[2][6];
    assert(obd_request(&transport, 0x03, NULL, 0, response, sizeof response, &length) == OBD_OK);
    assert(obd_decode_dtcs(response, length, dtcs, 2) == 3 && strcmp(dtcs[0], "P0118") == 0);

    // Servicio permitido que el simulador no implementa: respuesta negativa 0x11.
    const uint8_t vin = 0x02;
    assert(obd_request(&transport, 0x09, &vin, 1, response, sizeof response, &length) ==
           OBD_ERR_NEGATIVE);
    assert(response[1] == 0x09 && response[2] == 0x11);

    // PID no soportado: subFunctionNotSupported.
    assert(obd_request_pid(&transport, 0xFF, response, sizeof response, &length) ==
           OBD_ERR_NEGATIVE);
    assert(response[2] == 0x12);
}

int main(void)
{
    check_allowed();
    check_blocked_never_reaches_transport();
    check_negative_response();
    check_bad_responses();
    check_request_pid();
    check_request_all();
    check_arguments();
    check_simulated();
    return 0;
}
