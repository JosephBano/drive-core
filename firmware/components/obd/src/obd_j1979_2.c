#include "obd_j1979_2.h"

#include <string.h>

enum {
    CURRENT_DATA = 0x01,
    POSITIVE = 0x40,
    READ_DATA = 0x22,
    READ_DTC = 0x19,
    DID_PIDS = 0xF4, // primer byte del DID; el segundo es el PID
    BY_MASK = 0x42,
    PERMANENT = 0x55,
    EMISSIONS = 0x33, // grupo funcional
    STATUS_PENDING = 0x04,
    STATUS_CONFIRMED = 0x08,
    SEVERITY_ALL = 0x1E, // clases A, B1, B2 y C
    DATA_HEADER = 3,        // 62 F4 <pid>
    BY_MASK_HEADER = 6,     // 59 42 33 <estados> <severidades> <formato>
    BY_MASK_RECORD = 5,     // severidad, 3 bytes de DTC, estado
    PERMANENT_HEADER = 5,   // 59 55 33 <estados> <formato>
    PERMANENT_RECORD = 4,   // 3 bytes de DTC, estado
    MAX_DATA = 4
};

typedef struct {
    uint8_t service;
    uint8_t data[MAX_DATA];
    size_t length;
} uds_request_t;

// false si el servicio no tiene equivalente.
static bool translate_request(uint8_t service, const uint8_t *data, size_t length,
                              uds_request_t *uds)
{
    if (service == CURRENT_DATA && length == 1 && data) {
        *uds = (uds_request_t){READ_DATA, {DID_PIDS, data[0]}, 2};
    } else if (service == OBD_SERVICE_STORED_DTCS && length == 0) {
        *uds = (uds_request_t){READ_DTC, {BY_MASK, EMISSIONS, STATUS_CONFIRMED, SEVERITY_ALL}, 4};
    } else if (service == OBD_SERVICE_PENDING_DTCS && length == 0) {
        *uds = (uds_request_t){READ_DTC, {BY_MASK, EMISSIONS, STATUS_PENDING, SEVERITY_ALL}, 4};
    } else if (service == OBD_SERVICE_PERMANENT_DTCS && length == 0) {
        *uds = (uds_request_t){READ_DTC, {PERMANENT, EMISSIONS}, 2};
    } else {
        return false;
    }
    return true;
}

// Lista de DTC en la forma clásica de CAN: SID, cantidad y pares. skip: bytes del registro
// antes del DTC. Devuelve 0 si la respuesta no tiene la forma esperada.
static size_t translate_dtcs(uint8_t service, uint8_t *reply, size_t length, size_t header,
                             size_t record, size_t skip)
{
    if (length < header || reply[2] != EMISSIONS || (length - header) % record != 0 ||
        (length - header) / record > UINT8_MAX) {
        return 0;
    }
    const size_t count = (length - header) / record;
    for (size_t i = 0; i < count; ++i) {
        memmove(reply + 2 + 2 * i, reply + header + record * i + skip, 2);
    }
    reply[0] = (uint8_t)(service + POSITIVE);
    reply[1] = (uint8_t)count;
    return 2 + 2 * count;
}

// Reescribe en su sitio una respuesta ya validada por obd_request (62, 59 o 7F). La clásica
// nunca es más larga. 0 si no corresponde a la solicitud.
static size_t translate_reply(uint8_t service, const uds_request_t *uds, uint8_t *reply,
                              size_t length)
{
    if (reply[0] == OBD_NEGATIVE_RESPONSE) {
        reply[1] = service;
        return length;
    }
    if (uds->service == READ_DATA) {
        if (length <= DATA_HEADER || reply[1] != uds->data[0] || reply[2] != uds->data[1]) {
            return 0;
        }
        reply[0] = (uint8_t)(service + POSITIVE);
        memmove(reply + 1, reply + 2, length - 2);
        return length - 1;
    }
    if (length < 3 || reply[1] != uds->data[0]) {
        return 0;
    }
    return reply[1] == BY_MASK
               ? translate_dtcs(service, reply, length, BY_MASK_HEADER, BY_MASK_RECORD, 1)
               : translate_dtcs(service, reply, length, PERMANENT_HEADER, PERMANENT_RECORD, 0);
}

static size_t request(void *context, uint8_t service, const uint8_t *data, size_t data_len,
                      uint8_t *response, size_t capacity)
{
    obd_j1979_2_t *self = context;
    uds_request_t uds;
    size_t length = 0;
    if (!translate_request(service, data, data_len, &uds)) {
        return 0;
    }
    const obd_status_t status = obd_request(&self->inner, uds.service, uds.data, uds.length,
                                            self->buffer, sizeof self->buffer, &length);
    if (status != OBD_OK && status != OBD_ERR_NEGATIVE) {
        return 0;
    }
    length = translate_reply(service, &uds, self->buffer, length);
    if (length > capacity) {
        return 0;
    }
    memcpy(response, self->buffer, length);
    return length;
}

static size_t request_all(void *context, uint8_t service, const uint8_t *data, size_t data_len,
                          uint8_t *buffer, size_t capacity, obd_reply_t *replies,
                          size_t max_replies)
{
    obd_j1979_2_t *self = context;
    uds_request_t uds;
    obd_reply_t received[OBD_MAX_ECUS];
    size_t count = 0;
    if (!translate_request(service, data, data_len, &uds)) {
        return 0;
    }
    const obd_status_t status =
        obd_request_all(&self->inner, uds.service, uds.data, uds.length, self->buffer,
                        sizeof self->buffer, received, &count);
    if ((status != OBD_OK && status != OBD_ERR_NEGATIVE) || count > max_replies) {
        return 0;
    }
    size_t used = 0;
    for (size_t i = 0; i < count; ++i) {
        uint8_t *reply = self->buffer + received[i].offset;
        const size_t length = translate_reply(service, &uds, reply, received[i].length);
        if (length == 0 || length > capacity - used) {
            return 0; // ni una sola a medias
        }
        memcpy(buffer + used, reply, length);
        replies[i] = (obd_reply_t){received[i].ecu, used, length};
        used += length;
    }
    return count;
}

obd_transport_t obd_j1979_2_transport(obd_j1979_2_t *self, obd_transport_t inner)
{
    self->inner = inner;
    return (obd_transport_t){.request = request, .context = self,
                             .request_all = inner.request_all ? request_all : NULL};
}
