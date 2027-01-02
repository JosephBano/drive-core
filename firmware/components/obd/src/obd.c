#include "obd.h"
#include "obd_policy.h"

#include <string.h>

enum {
    MODE_CURRENT_DATA = 0x01,
    CURRENT_DATA_RESPONSE = 0x41,
    KLINE_DTC_MESSAGE = 7,
    COOLANT = 0x05,
    RPM = 0x0C,
    SPEED = 0x0D,
    POSITIVE_RESPONSE_OFFSET = 0x40,
    NRC_SERVICE_NOT_SUPPORTED = 0x11,
    NRC_SUBFUNCTION_NOT_SUPPORTED = 0x12
};

// Positiva, negativa o inválida, según el servicio pedido.
static obd_status_t classify(uint8_t service, const uint8_t *response, size_t length)
{
    if (response[0] == OBD_NEGATIVE_RESPONSE) {
        return length < 3 || response[1] != service ? OBD_ERR_MALFORMED : OBD_ERR_NEGATIVE;
    }
    return response[0] == (uint8_t)(service + POSITIVE_RESPONSE_OFFSET) ? OBD_OK
                                                                        : OBD_ERR_MALFORMED;
}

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
    if (!obd_policy_authorize(service, data, data_len)) {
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
    obd_status_t status = classify(service, response, received);
    if (status != OBD_ERR_MALFORMED) {
        *length = received;
    }
    return status;
}

obd_status_t obd_request_all(const obd_transport_t *transport, uint8_t service,
                             const uint8_t *data, size_t data_len, uint8_t *buffer,
                             size_t capacity, obd_reply_t replies[OBD_MAX_ECUS], size_t *count)
{
    if (count) {
        *count = 0;
    }
    if (!count || !replies) {
        return OBD_ERR_ARGUMENT;
    }
    if (!transport || !transport->request_all) {
        size_t length = 0;
        obd_status_t status =
            obd_request(transport, service, data, data_len, buffer, capacity, &length);
        if (status == OBD_OK || status == OBD_ERR_NEGATIVE) {
            replies[0] = (obd_reply_t){0, 0, length};
            *count = 1;
        }
        return status;
    }
    if ((data_len > 0 && !data) || data_len > OBD_MAX_REQUEST_DATA || !buffer ||
        capacity == 0) {
        return OBD_ERR_ARGUMENT;
    }
    if (!obd_policy_authorize(service, data, data_len)) {
        return OBD_ERR_REJECTED;
    }

    size_t received = transport->request_all(transport->context, service, data, data_len, buffer,
                                             capacity, replies, OBD_MAX_ECUS);
    if (received == 0) {
        return OBD_ERR_NO_RESPONSE;
    }
    if (received > OBD_MAX_ECUS) {
        return OBD_ERR_MALFORMED;
    }
    // Las positivas se juntan al principio; si no hay ninguna, quedan todas.
    size_t positive = 0;
    for (size_t i = 0; i < received; ++i) {
        const obd_reply_t reply = replies[i];
        if (reply.length == 0 || reply.offset > capacity ||
            reply.length > capacity - reply.offset) {
            return OBD_ERR_MALFORMED;
        }
        obd_status_t status = classify(service, buffer + reply.offset, reply.length);
        if (status == OBD_ERR_MALFORMED) {
            return status;
        }
        if (status == OBD_OK) {
            replies[positive++] = reply;
        }
    }
    *count = positive > 0 ? positive : received;
    return positive > 0 ? OBD_OK : OBD_ERR_NEGATIVE;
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

bool obd_decode_param(obd_param_t param, const uint8_t *response, size_t length, double *value)
{
    if (!response || !value || (unsigned)param >= OBD_PARAM_COUNT) {
        return false;
    }
    const obd_param_def_t *def = &OBD_PARAMS[param];
    if (length < 2u + def->start + def->bytes ||
        response[0] != (uint8_t)(def->service + POSITIVE_RESPONSE_OFFSET) ||
        response[1] != def->pid) {
        return false;
    }

    const uint8_t *data = response + 2 + def->start;
    uint32_t bytes = 0;
    for (size_t i = 0; i < def->bytes; ++i) {
        bytes = bytes << 8 | data[i];
    }
    const int64_t range = (int64_t)1 << def->width;
    int64_t raw = (int64_t)(bytes >> def->shift) & (range - 1);
    if (def->is_signed && raw >= range / 2) {
        raw -= range;
    }
    *value = (double)raw * def->scale + def->offset;
    return true;
}

bool obd_decode(uint8_t pid, const uint8_t *response, size_t length, double *value)
{
    obd_param_t found = OBD_PARAM_COUNT;
    for (unsigned i = 0; i < OBD_PARAM_COUNT; ++i) {
        if (OBD_PARAMS[i].service == MODE_CURRENT_DATA && OBD_PARAMS[i].pid == pid) {
            if (found != OBD_PARAM_COUNT) {
                return false;
            }
            found = (obd_param_t)i;
        }
    }
    return obd_decode_param(found, response, length, value);
}

static unsigned simulated_load(unsigned phase)
{
    return phase <= 10 ? phase : 20 - phase;
}

double obd_simulate_battery_voltage(unsigned step)
{
    return 13.6 + 0.1 * (double)(simulated_load(step % 20) / 2);
}

size_t obd_simulate(unsigned step, const uint8_t request[2], uint8_t response[4])
{
    if (request[0] != MODE_CURRENT_DATA) {
        return 0;
    }

    // Ciclo reproducible con salida, aceleración y frenado.
    unsigned phase = step % 20;
    unsigned load = simulated_load(phase);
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
    case OBD_SERVICE_STORED_DTCS:
    case OBD_SERVICE_PENDING_DTCS:
    case OBD_SERVICE_PERMANENT_DTCS:
        return data_len == 0 ? obd_simulate_dtc_service(*step, service, response, capacity) : 0;
    default:
        return negative_response(service, NRC_SERVICE_NOT_SUPPORTED, response, capacity);
    }
}

enum {
    VIN_INFOTYPE = 0x02,
    KLINE_VIN_MESSAGES = 5,
    KLINE_VIN_DATA = 4 // bytes de datos por mensaje de línea K
};

static bool is_vin_char(uint8_t c)
{
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z' && c != 'I' && c != 'O' && c != 'Q');
}

// Copia los datos del VIN quitando el relleno 00 inicial y valida 17 caracteres.
static bool copy_vin(const uint8_t *data, size_t length, char vin[OBD_VIN_LENGTH + 1])
{
    while (length > OBD_VIN_LENGTH && *data == 0x00) {
        ++data;
        --length;
    }
    if (length != OBD_VIN_LENGTH) {
        return false;
    }
    for (size_t i = 0; i < OBD_VIN_LENGTH; ++i) {
        if (!is_vin_char(data[i])) {
            return false;
        }
    }
    memcpy(vin, data, OBD_VIN_LENGTH);
    vin[OBD_VIN_LENGTH] = '\0';
    return true;
}

bool obd_parse_vin(const uint8_t *response, size_t length, char vin[OBD_VIN_LENGTH + 1])
{
    if (!vin) {
        return false;
    }
    vin[0] = '\0';
    const uint8_t sid = OBD_SERVICE_VEHICLE_INFO + POSITIVE_RESPONSE_OFFSET;
    if (!response || length < 3 || response[0] != sid || response[1] != VIN_INFOTYPE) {
        return false;
    }

    // Línea K: 5 mensajes de 7 bytes numerados 1..5.
    if (length == KLINE_VIN_MESSAGES * KLINE_DTC_MESSAGE) {
        uint8_t data[KLINE_VIN_MESSAGES * KLINE_VIN_DATA];
        for (size_t m = 0; m < KLINE_VIN_MESSAGES; ++m) {
            const uint8_t *message = response + m * KLINE_DTC_MESSAGE;
            if (message[0] != sid || message[1] != VIN_INFOTYPE || message[2] != m + 1) {
                return false;
            }
            memcpy(data + m * KLINE_VIN_DATA, message + 3, KLINE_VIN_DATA);
        }
        return copy_vin(data, sizeof data, vin);
    }

    // CAN: 49 02 <número de elementos = 1> + VIN.
    return response[2] == 0x01 && copy_vin(response + 3, length - 3, vin);
}

obd_status_t obd_read_vin(const obd_transport_t *transport, char vin[OBD_VIN_LENGTH + 1])
{
    if (!vin) {
        return OBD_ERR_ARGUMENT;
    }
    vin[0] = '\0';
    const uint8_t infotype = VIN_INFOTYPE;
    uint8_t response[48];
    size_t length = 0;
    obd_status_t status = obd_request(transport, OBD_SERVICE_VEHICLE_INFO, &infotype, 1,
                                      response, sizeof response, &length);
    if (status != OBD_OK) {
        return status;
    }
    return obd_parse_vin(response, length, vin) ? OBD_OK : OBD_ERR_MALFORMED;
}

static bool is_dtc_response(uint8_t sid)
{
    return sid == OBD_SERVICE_STORED_DTCS + POSITIVE_RESPONSE_OFFSET ||
           sid == OBD_SERVICE_PENDING_DTCS + POSITIVE_RESPONSE_OFFSET ||
           sid == OBD_SERVICE_PERMANENT_DTCS + POSITIVE_RESPONSE_OFFSET;
}

// true si la respuesta son mensajes de línea K de 7 bytes con el mismo SID.
static bool is_kline_messages(const uint8_t *response, size_t length)
{
    if (length % KLINE_DTC_MESSAGE != 0) {
        return false;
    }
    for (size_t i = 0; i < length; i += KLINE_DTC_MESSAGE) {
        if (response[i] != response[0]) {
            return false;
        }
    }
    return true;
}

static bool is_can_response(const uint8_t *response, size_t length)
{
    return length % 2 == 0 && (size_t)response[1] * 2u == length - 2;
}

// Formatea los pares [inicio, fin) y devuelve cuántos DTC (distintos de 00 00) hay.
static int decode_pairs(const uint8_t *pairs, size_t length, char out_dtcs[][6],
                        size_t max_dtcs, int decoded)
{
    static const char prefixes[4] = {'P', 'C', 'B', 'U'};
    static const char hex_digits[] = "0123456789ABCDEF";

    for (size_t i = 0; i + 1 < length; i += 2) {
        uint8_t hi = pairs[i];
        uint8_t lo = pairs[i + 1];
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

int obd_decode_dtcs(const uint8_t *response, size_t length, char out_dtcs[][6], size_t max_dtcs)
{
    if (!response || length < 1 || !is_dtc_response(response[0])) {
        return -1;
    }
    if (length == 1) {
        return 0;
    }

    bool kline = is_kline_messages(response, length);
    bool can = is_can_response(response, length);
    if (kline == can) {
        return -1; // ni uno ni otro, o ambiguo
    }

    if (can) {
        return decode_pairs(response + 2, length - 2, out_dtcs, max_dtcs, 0);
    }
    int decoded = 0;
    for (size_t i = 0; i < length; i += KLINE_DTC_MESSAGE) {
        decoded = decode_pairs(response + i + 1, KLINE_DTC_MESSAGE - 1, out_dtcs, max_dtcs,
                               decoded);
    }
    return decoded;
}

size_t obd_simulate_dtc_service(unsigned step, uint8_t service, uint8_t *response,
                                size_t max_length)
{
    if (!response || max_length < KLINE_DTC_MESSAGE) {
        return 0;
    }

    // Pares hi/lo: P0118 (temperatura del refrigerante alta), P0133 (sonda O2 lenta),
    // P0300 (fallo de encendido aleatorio).
    static const uint8_t none[6] = {0};
    static const uint8_t one[6] = {0x01, 0x18};
    static const uint8_t three[6] = {0x01, 0x18, 0x01, 0x33, 0x03, 0x00};
    unsigned phase = step % 20;
    const uint8_t *pairs;

    switch (service) {
    case OBD_SERVICE_STORED_DTCS:
        pairs = phase < 10 ? none : phase < 15 ? one : three;
        break;
    case OBD_SERVICE_PENDING_DTCS:
        // El P0118 aparece como pendiente antes de confirmarse en el paso 10.
        pairs = phase >= 5 && phase < 10 ? one : none;
        break;
    case OBD_SERVICE_PERMANENT_DTCS:
        pairs = none;
        break;
    default:
        return 0;
    }

    response[0] = (uint8_t)(service + POSITIVE_RESPONSE_OFFSET);
    memcpy(response + 1, pairs, KLINE_DTC_MESSAGE - 1);
    return KLINE_DTC_MESSAGE;
}

size_t obd_simulate_dtcs(unsigned step, uint8_t *response, size_t max_length)
{
    return obd_simulate_dtc_service(step, OBD_SERVICE_STORED_DTCS, response, max_length);
}
