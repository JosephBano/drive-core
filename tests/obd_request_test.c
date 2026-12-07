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
    memcpy(response, mock->reply, mock->reply_len < capacity ? mock->reply_len : capacity);
    return mock->reply_len;
}

static obd_status_t run(mock_t *mock, uint8_t service, const uint8_t *data, size_t data_len,
                        uint8_t *response, size_t capacity, size_t *length)
{
    const obd_transport_t transport = {mock_request, mock};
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
    const obd_transport_t transport = {mock_request, &mock};
    assert(obd_request_pid(&transport, 0x0D, response, sizeof response, &length) == OBD_OK);
    assert(mock.service == 0x01 && mock.data_len == 1 && mock.data[0] == 0x0D);
    assert(length == 3);

    // Truncada: falta el eco del PID.
    const uint8_t no_pid[] = {0x41};
    mock_t truncated = {.reply = no_pid, .reply_len = sizeof no_pid};
    const obd_transport_t truncated_transport = {mock_request, &truncated};
    assert(obd_request_pid(&truncated_transport, 0x0D, response, sizeof response, &length) ==
           OBD_ERR_MALFORMED);

    // Eco de otro PID.
    const uint8_t other_pid[] = {0x41, 0x05, 0x7E};
    mock_t other = {.reply = other_pid, .reply_len = sizeof other_pid};
    const obd_transport_t other_transport = {mock_request, &other};
    assert(obd_request_pid(&other_transport, 0x0D, response, sizeof response, &length) ==
           OBD_ERR_MALFORMED);
}

static void check_arguments(void)
{
    const uint8_t reply[] = {0x41, 0x0C, 0x1A, 0xF8};
    mock_t mock = {.reply = reply, .reply_len = sizeof reply};
    const obd_transport_t transport = {mock_request, &mock};
    const obd_transport_t empty = {NULL, NULL};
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
    const obd_transport_t transport = {obd_simulated_request, &step};
    uint8_t response[8];
    size_t length = 0;
    double rpm = 0.0;

    assert(obd_request_pid(&transport, 0x0C, response, sizeof response, &length) == OBD_OK);
    assert(obd_decode(0x0C, response, length, &rpm) && rpm == 1600.0);

    char dtcs[2][6];
    assert(obd_request(&transport, 0x03, NULL, 0, response, sizeof response, &length) == OBD_OK);
    assert(obd_decode_dtcs(response, length, dtcs, 2) == 1 && strcmp(dtcs[0], "P0118") == 0);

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
    check_arguments();
    check_simulated();
    return 0;
}
