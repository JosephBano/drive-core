#include "obd.h"
#include "obd_policy.h"

#include <string.h>

enum {
    MODE_CURRENT_DATA = 0x01,
    MODE_STORED_DTCS = 0x03,
    CURRENT_DATA_RESPONSE = 0x41,
    STORED_DTCS_RESPONSE = 0x43,
    COOLANT = 0x05,
    RPM = 0x0C,
    SPEED = 0x0D,
    POSITIVE_RESPONSE_OFFSET = 0x40,
    NRC_SERVICE_NOT_SUPPORTED = 0x11,
    NRC_SUBFUNCTION_NOT_SUPPORTED = 0x12
};

obd_status_t obd_request(const obd_transport_t *transport, uint8_t service, const uint8_t *data,
                         size_t data_len, uint8_t *response, size_t capacity, size_t *length)
{
    if (length) {
        *length = 0;
    }
    if (!transport || !transport->request || (data_len > 0 && !data) ||
        data_len > OBD_MAX_REQUEST_DATA || !response || capacity == 0 || !length) {
        return OBD_ERR_ARGUMENT;
    }
    if (!obd_policy_authorize(service)) {
        return OBD_ERR_REJECTED;
    }

    size_t received =
        transport->request(transport->context, service, data, data_len, response, capacity);
    if (received == 0) {
        return OBD_ERR_NO_RESPONSE;
    }
    if (received > capacity) {
        return OBD_ERR_MALFORMED;
    }
    if (response[0] == OBD_NEGATIVE_RESPONSE) {
        if (received < 3 || response[1] != service) {
            return OBD_ERR_MALFORMED;
        }
        *length = received;
        return OBD_ERR_NEGATIVE;
    }
    if (response[0] != (uint8_t)(service + POSITIVE_RESPONSE_OFFSET)) {
        return OBD_ERR_MALFORMED;
    }
    *length = received;
    return OBD_OK;
}

obd_status_t obd_request_pid(const obd_transport_t *transport, uint8_t pid, uint8_t *response,
                             size_t capacity, size_t *length)
{
    obd_status_t status =
        obd_request(transport, MODE_CURRENT_DATA, &pid, 1, response, capacity, length);
    if (status == OBD_OK && (*length < 2 || response[1] != pid)) {
        *length = 0;
        return OBD_ERR_MALFORMED;
    }
    return status;
}

bool obd_decode(uint8_t pid, const uint8_t *response, size_t length, double *value)
{
    if (!response || !value || length < 3 ||
        response[0] != CURRENT_DATA_RESPONSE || response[1] != pid) {
        return false;
    }

    switch (pid) {
    case RPM:
        if (length < 4) {
            return false;
        }
        *value = (256u * response[2] + response[3]) / 4.0;
        return true;
    case SPEED:
        *value = response[2];
        return true;
    case COOLANT:
        *value = (int)response[2] - 40;
        return true;
    default:
        return false;
    }
}

size_t obd_simulate(unsigned step, const uint8_t request[2], uint8_t response[4])
{
    if (request[0] != MODE_CURRENT_DATA) {
        return 0;
    }

    // Ciclo reproducible con salida, aceleración y frenado.
    unsigned phase = step % 20;
    unsigned load = phase <= 10 ? phase : 20 - phase;
    response[0] = CURRENT_DATA_RESPONSE;
    response[1] = request[1];

    switch (request[1]) {
    case RPM: {
        unsigned raw = (800 + 200 * load) * 4;
        response[2] = (uint8_t)(raw >> 8);
        response[3] = (uint8_t)raw;
        return 4;
    }
    case SPEED:
        response[2] = (uint8_t)(6 * load);
        return 3;
    case COOLANT:
        response[2] = (uint8_t)(110 + phase);
        return 3;
    default:
        return 0;
    }
}

static size_t negative_response(uint8_t service, uint8_t nrc, uint8_t *response,
                                size_t capacity)
{
    if (capacity < 3) {
        return 0;
    }
    response[0] = OBD_NEGATIVE_RESPONSE;
    response[1] = service;
    response[2] = nrc;
    return 3;
}

size_t obd_simulated_request(void *context, uint8_t service, const uint8_t *data,
                             size_t data_len, uint8_t *response, size_t capacity)
{
    const unsigned *step = context;
    if (!step || !response) {
        return 0;
    }

    switch (service) {
    case MODE_CURRENT_DATA: {
        if (data_len != 1 || !data) {
            return negative_response(service, NRC_SUBFUNCTION_NOT_SUPPORTED, response, capacity);
        }
        const uint8_t request[] = {MODE_CURRENT_DATA, data[0]};
        uint8_t payload[4];
        size_t length = obd_simulate(*step, request, payload);
        if (length == 0) {
            return negative_response(service, NRC_SUBFUNCTION_NOT_SUPPORTED, response, capacity);
        }
        if (length > capacity) {
            return 0;
        }
        memcpy(response, payload, length);
        return length;
    }
    case MODE_STORED_DTCS:
        return data_len == 0 ? obd_simulate_dtcs(*step, response, capacity) : 0;
    default:
        return negative_response(service, NRC_SERVICE_NOT_SUPPORTED, response, capacity);
    }
}

int obd_decode_dtcs(const uint8_t *response, size_t length, char out_dtcs[][6], size_t max_dtcs)
{
    static const char prefixes[4] = {'P', 'C', 'B', 'U'};
    static const char hex_digits[] = "0123456789ABCDEF";

    if (!response || length < 1 || response[0] != STORED_DTCS_RESPONSE) {
        return -1;
    }

    size_t start = 1;
    if (length == 1) {
        return 0;
    }

    if ((length - 1) % 2 == 0) {
        // Formato ISO 9141 / KWP2000: 0x43 [hi lo]...
        start = 1;
    } else if (length >= 2 && (length - 2) % 2 == 0 &&
               (size_t)response[1] * 2u == (length - 2)) {
        // Formato CAN ISO 15765-4: 0x43 <count> [hi lo]...
        start = 2;
    } else {
        return -1;
    }

    int decoded = 0;
    for (size_t i = start; i + 1 < length; i += 2) {
        uint8_t hi = response[i];
        uint8_t lo = response[i + 1];
        if (hi == 0x00 && lo == 0x00) {
            continue;
        }
        if (out_dtcs && (size_t)decoded < max_dtcs) {
            out_dtcs[decoded][0] = prefixes[(hi >> 6) & 0x03];
            out_dtcs[decoded][1] = (char)('0' + ((hi >> 4) & 0x03));
            out_dtcs[decoded][2] = hex_digits[hi & 0x0F];
            out_dtcs[decoded][3] = hex_digits[(lo >> 4) & 0x0F];
            out_dtcs[decoded][4] = hex_digits[lo & 0x0F];
            out_dtcs[decoded][5] = '\0';
        }
        ++decoded;
    }

    return decoded;
}

size_t obd_simulate_dtcs(unsigned step, uint8_t *response, size_t max_length)
{
    if (!response || max_length < 3) {
        return 0;
    }

    unsigned phase = step % 20;
    response[0] = STORED_DTCS_RESPONSE;

    // Simula un DTC P0118 (sensor de temperatura alto) durante el tramo caliente del ciclo
    if (phase >= 15) {
        response[1] = 0x01;
        response[2] = 0x18;
        return 3;
    }

    // Sin DTCs activos (padding 00 00)
    response[1] = 0x00;
    response[2] = 0x00;
    return 3;
}
