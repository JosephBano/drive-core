// Pruebas del transporte SAE J1979-2 (M4.1, issue #24): cada solicitud clásica sale como UDS y
// la respuesta vuelve con la forma clásica, o no vuelve.

#include "obd_j1979_2.h"
#include "obd_pids.h"

#include <assert.h>
#include <string.h>

typedef struct {
    uint32_t ecu;
    uint8_t bytes[64];
    size_t length;
} frame_t;

typedef struct {
    frame_t frames[2];
    size_t count;
    uint8_t sent[8]; // servicio y datos de la última solicitud
    size_t sent_length;
    unsigned calls;
} vehicle_t;

static size_t uds_request_all(void *context, uint8_t service, const uint8_t *data,
                              size_t data_len, uint8_t *buffer, size_t capacity,
                              obd_reply_t *replies, size_t max_replies)
{
    vehicle_t *vehicle = context;
    ++vehicle->calls;
    vehicle->sent[0] = service;
    assert(data_len < sizeof vehicle->sent);
    memcpy(vehicle->sent + 1, data, data_len);
    vehicle->sent_length = 1 + data_len;
    size_t used = 0;
    assert(vehicle->count <= max_replies);
    for (size_t i = 0; i < vehicle->count; ++i) {
        const frame_t *frame = &vehicle->frames[i];
        assert(used + frame->length <= capacity);
        memcpy(buffer + used, frame->bytes, frame->length);
        replies[i] = (obd_reply_t){frame->ecu, used, frame->length};
        used += frame->length;
    }
    return vehicle->count;
}

static size_t uds_request(void *context, uint8_t service, const uint8_t *data, size_t data_len,
                          uint8_t *response, size_t capacity)
{
    obd_reply_t replies[2];
    return uds_request_all(context, service, data, data_len, response, capacity, replies, 2) > 0
               ? replies[0].length
               : 0;
}

static obd_j1979_2_t uds;

static obd_transport_t transport_for(vehicle_t *vehicle)
{
    const obd_transport_t inner = {
        .request = uds_request, .context = vehicle, .request_all = uds_request_all};
    return obd_j1979_2_transport(&uds, inner);
}

#define BYTES(...) {__VA_ARGS__}, sizeof((const uint8_t[]){__VA_ARGS__})
#define SENT(vehicle, ...)                                                       \
    assert((vehicle).sent_length == sizeof((const uint8_t[]){__VA_ARGS__}) &&    \
           memcmp((vehicle).sent, (const uint8_t[]){__VA_ARGS__}, (vehicle).sent_length) == 0)

static void check_pid(void)
{
    vehicle_t vehicle = {.frames = {{0x7E8, BYTES(0x62, 0xF4, 0x0C, 0x1A, 0xF8)}}, .count = 1};
    const obd_transport_t transport = transport_for(&vehicle);
    uint8_t response[4]; // justo lo que ocupa la respuesta clásica
    size_t length = 0;
    double rpm = 0;
    assert(obd_request_pid(&transport, 0x0C, response, sizeof response, &length) == OBD_OK);
    SENT(vehicle, 0x22, 0xF4, 0x0C);
    assert(length == 4 && obd_decode(0x0C, response, length, &rpm) && rpm == 1726);

    // No cabe, es de otro DID o no trae datos: no hay lectura.
    assert(obd_request_pid(&transport, 0x0C, response, 3, &length) == OBD_ERR_NO_RESPONSE);
    assert(obd_request_pid(&transport, 0x0D, response, sizeof response, &length) != OBD_OK);
    vehicle.frames[0].length = 3;
    assert(obd_request_pid(&transport, 0x0C, response, sizeof response, &length) != OBD_OK);

    // La negativa se informa como del servicio pedido, con su NRC.
    vehicle.frames[0] = (frame_t){0x7E8, BYTES(0x7F, 0x22, 0x31)};
    assert(obd_request_pid(&transport, 0x0C, response, sizeof response, &length) ==
           OBD_ERR_NEGATIVE);
    assert(length == 3 && response[1] == 0x01 && response[2] == 0x31);
}

static void check_masks(void)
{
    vehicle_t vehicle = {.frames = {{0x7E8, BYTES(0x62, 0xF4, 0x00, 0x00, 0x18, 0x00, 0x00)},
                                    {0x7E9, BYTES(0x62, 0xF4, 0x00, 0x00, 0x08, 0x00, 0x00)}},
                         .count = 2};
    const obd_transport_t transport = transport_for(&vehicle);
    obd_pids_t pids;
    assert(obd_discover_pids(&transport, &pids) == OBD_OK);
    SENT(vehicle, 0x22, 0xF4, 0x00);
    assert(pids.complete && pids.ecu_count == 2 && pids.ecus[1].ecu == 0x7E9);
    assert(obd_pid_supported(&pids, 0x0C) && obd_pid_supported(&pids, 0x0D));
    assert(!obd_pid_supported(&pids, 0x05) && !obd_pid_set_has(&pids.ecus[1].pids, 0x0C));
}

static int read_dtcs(const obd_transport_t *transport, uint8_t service, char codes[4][6])
{
    uint8_t buffer[64];
    obd_reply_t replies[OBD_MAX_ECUS];
    size_t count = 0;
    if (obd_request_all(transport, service, NULL, 0, buffer, sizeof buffer, replies, &count) !=
        OBD_OK) {
        return -1;
    }
    assert(count == 1);
    return obd_decode_dtcs(buffer + replies[0].offset, replies[0].length, codes, 4);
}

static void check_dtcs(void)
{
    char codes[4][6];
    vehicle_t vehicle = {.frames = {{0x7E8, BYTES(0x59, 0x42, 0x33, 0xFF, 0x1E, 0x04, //
                                                  0x02, 0x01, 0x18, 0x13, 0x2F,       //
                                                  0x04, 0xC1, 0x00, 0x87, 0x08)}},
                         .count = 1};
    const obd_transport_t transport = transport_for(&vehicle);
    assert(read_dtcs(&transport, OBD_SERVICE_STORED_DTCS, codes) == 2);
    SENT(vehicle, 0x19, 0x42, 0x33, 0x08, 0x1E);
    assert(strcmp(codes[0], "P0118") == 0 && strcmp(codes[1], "U0100") == 0);
    assert(read_dtcs(&transport, OBD_SERVICE_PENDING_DTCS, codes) == 2);
    SENT(vehicle, 0x19, 0x42, 0x33, 0x04, 0x1E);

    // La respuesta a 42 no vale como lista de permanentes, ni una cortada o de otro grupo.
    assert(read_dtcs(&transport, OBD_SERVICE_PERMANENT_DTCS, codes) == -1);
    SENT(vehicle, 0x19, 0x55, 0x33);
    --vehicle.frames[0].length;
    assert(read_dtcs(&transport, OBD_SERVICE_STORED_DTCS, codes) == -1);
    ++vehicle.frames[0].length;
    vehicle.frames[0].bytes[2] = 0xD0;
    assert(read_dtcs(&transport, OBD_SERVICE_STORED_DTCS, codes) == -1);

    vehicle.frames[0] = (frame_t){0x7E8, BYTES(0x59, 0x42, 0x33, 0xFF, 0x1E, 0x04)};
    assert(read_dtcs(&transport, OBD_SERVICE_STORED_DTCS, codes) == 0);

    vehicle.frames[0] =
        (frame_t){0x7E8, BYTES(0x59, 0x55, 0x33, 0xFF, 0x04, 0x03, 0x00, 0x00, 0x08)};
    assert(read_dtcs(&transport, OBD_SERVICE_PERMANENT_DTCS, codes) == 1);
    assert(strcmp(codes[0], "P0300") == 0);
    vehicle.frames[0] = (frame_t){0x7E8, BYTES(0x59, 0x55, 0x33, 0xFF, 0x04)};
    assert(read_dtcs(&transport, OBD_SERVICE_PERMANENT_DTCS, codes) == 0);
}

// Lo que no tiene equivalente no llega al vehículo.
static void check_not_translated(void)
{
    vehicle_t vehicle = {0};
    const obd_transport_t transport = transport_for(&vehicle);
    char vin[OBD_VIN_LENGTH + 1];
    assert(obd_read_vin(&transport, vin) == OBD_ERR_NO_RESPONSE && vin[0] == '\0');
    const uint8_t freeze[] = {0x0C, 0x00};
    uint8_t response[8];
    size_t length;
    assert(obd_request(&transport, 0x02, freeze, 2, response, sizeof response, &length) ==
           OBD_ERR_NO_RESPONSE);
    assert(vehicle.calls == 0);
}

int main(void)
{
    check_pid();
    check_masks();
    check_dtcs();
    check_not_translated();
    return 0;
}
