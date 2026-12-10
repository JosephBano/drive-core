// Pruebas del descubrimiento de PIDs soportados (M1.3, issue #13).

#include "obd_pids.h"

#include <assert.h>
#include <string.h>

// Vehículo falso: cada fila es lo que contesta una ECU a 01 <pid>.
typedef struct {
    uint8_t pid;
    uint32_t ecu;
    uint8_t bytes[7];
    size_t length;
} row_t;

typedef struct {
    const row_t *rows;
    size_t count;
    uint8_t asked[16];
    size_t calls;
} vehicle_t;

static size_t vehicle_request_all(void *context, uint8_t service, const uint8_t *data,
                                  size_t data_len, uint8_t *buffer, size_t capacity,
                                  obd_reply_t *replies, size_t max_replies)
{
    vehicle_t *vehicle = context;
    assert(service == 0x01 && data_len == 1);
    assert(vehicle->calls < sizeof vehicle->asked);
    vehicle->asked[vehicle->calls++] = data[0];
    size_t count = 0;
    size_t used = 0;
    for (size_t i = 0; i < vehicle->count; ++i) {
        const row_t *row = &vehicle->rows[i];
        if (row->pid != data[0]) {
            continue;
        }
        assert(count < max_replies && used + row->length <= capacity);
        memcpy(buffer + used, row->bytes, row->length);
        replies[count++] = (obd_reply_t){row->ecu, used, row->length};
        used += row->length;
    }
    return count;
}

static size_t unused_request(void *context, uint8_t service, const uint8_t *data,
                             size_t data_len, uint8_t *response, size_t capacity)
{
    (void)context, (void)service, (void)data, (void)data_len, (void)response, (void)capacity;
    assert(false);
    return 0;
}

static obd_status_t discover(vehicle_t *vehicle, const row_t *rows, size_t count,
                             obd_pids_t *pids)
{
    *vehicle = (vehicle_t){.rows = rows, .count = count};
    const obd_transport_t transport = {
        .request = unused_request, .context = vehicle, .request_all = vehicle_request_all};
    return obd_discover_pids(&transport, pids);
}

#define ROWS(array) array, sizeof array / sizeof array[0]

static void check_supported(const obd_pids_t *pids, const uint8_t *expected, size_t count)
{
    for (unsigned pid = 0; pid < 256; ++pid) {
        bool found = memchr(expected, (int)pid, count) != NULL;
        assert(obd_pid_supported(pids, (uint8_t)pid) == found);
    }
}

// Aveo 2014 (KWP2000), máscaras leídas el 2026-12-10: dos bloques.
static void check_aveo(void)
{
    static const row_t rows[] = {
        {0x00, 0x11, {0x41, 0x00, 0xBE, 0x3E, 0xB8, 0x11}, 6},
        {0x20, 0x11, {0x41, 0x20, 0xC0, 0x00, 0x00, 0x00}, 6},
    };
    static const uint8_t expected[] = {0x01, 0x03, 0x04, 0x05, 0x06, 0x07, 0x0B,
                                       0x0C, 0x0D, 0x0E, 0x0F, 0x11, 0x13, 0x14,
                                       0x15, 0x1C, 0x20, 0x21, 0x22};
    vehicle_t vehicle;
    obd_pids_t pids;
    assert(discover(&vehicle, ROWS(rows), &pids) == OBD_OK);
    assert(pids.known && pids.complete);
    assert(vehicle.calls == 2 && vehicle.asked[0] == 0x00 && vehicle.asked[1] == 0x20);
    check_supported(&pids, expected, sizeof expected);
    assert(pids.ecu_count == 1 && pids.ecus[0].ecu == 0x11);
    assert(obd_pid_set_has(&pids.ecus[0].pids, 0x22) && !obd_pid_set_has(&pids.ecus[0].pids, 0x23));
}

// CAN con muchos PIDs: el motor llega al último bloque y la transmisión solo al primero.
static void check_can_many(void)
{
    static const row_t rows[] = {
        {0x00, 0x7E8, {0x41, 0x00, 0xBE, 0x3F, 0xA8, 0x13}, 6},
        {0x00, 0x7E9, {0x41, 0x00, 0x98, 0x18, 0x00, 0x00}, 6},
        {0x20, 0x7E8, {0x41, 0x20, 0x90, 0x15, 0xB0, 0x15}, 6},
        {0x40, 0x7E8, {0x41, 0x40, 0xFA, 0xDC, 0x80, 0x01}, 6},
        {0x60, 0x7E8, {0x41, 0x60, 0x00, 0x00, 0x00, 0x01}, 6},
        {0x80, 0x7E8, {0x41, 0x80, 0x00, 0x00, 0x00, 0x01}, 6},
        {0xA0, 0x7E8, {0x41, 0xA0, 0x04, 0x00, 0x00, 0x01}, 6},
        {0xC0, 0x7E8, {0x41, 0xC0, 0x00, 0x00, 0x00, 0x01}, 6},
        {0xE0, 0x7E8, {0x41, 0xE0, 0x80, 0x00, 0x00, 0x01}, 6},
    };
    vehicle_t vehicle;
    obd_pids_t pids;
    assert(discover(&vehicle, ROWS(rows), &pids) == OBD_OK);
    assert(pids.complete && vehicle.calls == 8 && vehicle.asked[7] == 0xE0);
    assert(pids.ecu_count == 2);
    assert(pids.ecus[0].ecu == 0x7E8 && pids.ecus[1].ecu == 0x7E9);
    // Por ECU y en conjunto.
    assert(obd_pid_set_has(&pids.ecus[1].pids, 0x0D) && !obd_pid_set_has(&pids.ecus[1].pids, 0x42));
    assert(obd_pid_supported(&pids, 0x42) && obd_pid_supported(&pids, 0xA6));
    assert(obd_pid_supported(&pids, 0xE1));
    assert(!obd_pid_supported(&pids, 0x02) && !obd_pid_supported(&pids, 0xA5));
    // El último bit del bloque E0 no existe como PID: no debe leerse como 00.
    assert(!obd_pid_supported(&pids, 0x00));
}

// Solo la transmisión tiene un segundo bloque: igual se pide.
static void check_union_continues(void)
{
    static const row_t rows[] = {
        {0x00, 0x7E8, {0x41, 0x00, 0x08, 0x18, 0x00, 0x00}, 6},
        {0x00, 0x7E9, {0x41, 0x00, 0x00, 0x08, 0x00, 0x01}, 6},
        {0x20, 0x7E9, {0x41, 0x20, 0x80, 0x00, 0x00, 0x00}, 6},
    };
    static const uint8_t expected[] = {0x05, 0x0C, 0x0D, 0x20, 0x21};
    vehicle_t vehicle;
    obd_pids_t pids;
    assert(discover(&vehicle, ROWS(rows), &pids) == OBD_OK);
    assert(vehicle.calls == 2);
    check_supported(&pids, expected, sizeof expected);
}

static void check_failures(void)
{
    vehicle_t vehicle;
    obd_pids_t pids;

    // Sin respuesta, o rechazada: desconocido, así que se pregunta por todo.
    memset(&pids, 0xFF, sizeof pids);
    assert(discover(&vehicle, NULL, 0, &pids) == OBD_ERR_NO_RESPONSE);
    assert(!pids.known && pids.ecu_count == 0 && vehicle.calls == 1);
    assert(obd_pid_supported(&pids, 0x0C) && obd_pid_supported(NULL, 0x0C));

    static const row_t refused[] = {{0x00, 0x11, {0x7F, 0x01, 0x12}, 3}};
    assert(discover(&vehicle, ROWS(refused), &pids) == OBD_ERR_NEGATIVE);
    assert(!pids.known);

    // Longitud equivocada, eco de otro bloque o una ECU a medias: no se confía.
    static const row_t truncated[] = {{0x00, 0x11, {0x41, 0x00, 0xBE, 0x3E, 0xB8}, 5}};
    assert(discover(&vehicle, ROWS(truncated), &pids) == OBD_ERR_MALFORMED && !pids.known);
    static const row_t wrong_echo[] = {{0x00, 0x11, {0x41, 0x20, 0xBE, 0x3E, 0xB8, 0x11}, 6}};
    assert(discover(&vehicle, ROWS(wrong_echo), &pids) == OBD_ERR_MALFORMED && !pids.known);
    static const row_t half[] = {
        {0x00, 0x7E8, {0x41, 0x00, 0xBE, 0x3E, 0xB8, 0x10}, 6},
        {0x00, 0x7E9, {0x41, 0x00, 0xBE}, 3},
    };
    assert(discover(&vehicle, ROWS(half), &pids) == OBD_ERR_MALFORMED && !pids.known);

    // Falla un bloque posterior: vale lo leído, marcado como incompleto.
    static const row_t partial[] = {{0x00, 0x11, {0x41, 0x00, 0xBE, 0x3E, 0xB8, 0x11}, 6}};
    assert(discover(&vehicle, ROWS(partial), &pids) == OBD_OK);
    assert(pids.known && !pids.complete && vehicle.calls == 2);
    assert(obd_pid_supported(&pids, 0x0C) && !obd_pid_supported(&pids, 0x21));

    // Una máscara vacía no dice nada: peor que no saber sería dejar de leer todo.
    static const row_t empty[] = {{0x00, 0x11, {0x41, 0x00, 0x00, 0x00, 0x00, 0x00}, 6}};
    assert(discover(&vehicle, ROWS(empty), &pids) == OBD_ERR_MALFORMED && !pids.known);

    obd_pid_set_add(NULL, 0x0C); // no hace nada
    assert(!obd_pid_set_has(NULL, 0x0C));
    assert(obd_discover_pids(NULL, &pids) == OBD_ERR_ARGUMENT);
    const obd_transport_t transport = {.request = unused_request, .context = NULL};
    assert(obd_discover_pids(&transport, NULL) == OBD_ERR_ARGUMENT);
}

int main(void)
{
    check_aveo();
    check_can_many();
    check_union_continues();
    check_failures();
    return 0;
}
