// Pruebas de DTC (M0.3, issue #7): decodificación de 03/07/0A, simulador y lectura periódica.

#include "dtc_monitor.h"
#include "obd.h"

#include <assert.h>
#include <string.h>

static int decode(const uint8_t *bytes, size_t length, char out[][6], size_t max)
{
    return obd_decode_dtcs(bytes, length, out, max);
}

static void check_decode_kline(void)
{
    char dtcs[8][6];

    // Un mensaje por servicio: 03, 07 y 0A, con relleno 00 00.
    const uint8_t stored[] = {0x43, 0x01, 0x18, 0x03, 0x00, 0x00, 0x00};
    assert(decode(stored, sizeof stored, dtcs, 8) == 2);
    assert(strcmp(dtcs[0], "P0118") == 0 && strcmp(dtcs[1], "P0300") == 0);

    const uint8_t pending[] = {0x47, 0x01, 0x71, 0x00, 0x00, 0x00, 0x00};
    assert(decode(pending, sizeof pending, dtcs, 8) == 1 && strcmp(dtcs[0], "P0171") == 0);

    const uint8_t permanent[] = {0x4A, 0xC1, 0x00, 0x00, 0x00, 0x00, 0x00};
    assert(decode(permanent, sizeof permanent, dtcs, 8) == 1 && strcmp(dtcs[0], "U0100") == 0);

    // Sin DTC, tal como respondió el Aveo a 03 y 07.
    const uint8_t none03[] = {0x43, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    const uint8_t none07[] = {0x47, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    const uint8_t none0a[] = {0x4A, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    assert(decode(none03, sizeof none03, dtcs, 8) == 0);
    assert(decode(none07, sizeof none07, dtcs, 8) == 0);
    assert(decode(none0a, sizeof none0a, dtcs, 8) == 0);

    // Varios mensajes (más de 3 DTC, o varias ECU): una línea de 7 bytes por mensaje.
    const uint8_t two_messages[] = {0x43, 0x01, 0x18, 0x03, 0x00, 0x01, 0x33,
                                    0x43, 0x01, 0x71, 0x00, 0x00, 0x00, 0x00};
    assert(decode(two_messages, sizeof two_messages, dtcs, 8) == 4);
    assert(strcmp(dtcs[0], "P0118") == 0 && strcmp(dtcs[1], "P0300") == 0);
    assert(strcmp(dtcs[2], "P0133") == 0 && strcmp(dtcs[3], "P0171") == 0);

    const uint8_t three_messages[] = {0x43, 0x01, 0x01, 0x01, 0x02, 0x01, 0x03,
                                      0x43, 0x01, 0x04, 0x01, 0x05, 0x01, 0x06,
                                      0x43, 0x01, 0x07, 0x00, 0x00, 0x00, 0x00};
    assert(decode(three_messages, sizeof three_messages, dtcs, 8) == 7);
    assert(strcmp(dtcs[6], "P0107") == 0);

    // Más DTC que espacio: se informa el total y solo se escriben los que caben.
    assert(decode(three_messages, sizeof three_messages, dtcs, 2) == 7);
    assert(strcmp(dtcs[1], "P0102") == 0);

    // Un mensaje de otro servicio en medio: inválido.
    const uint8_t mixed[] = {0x43, 0x01, 0x18, 0x00, 0x00, 0x00, 0x00,
                             0x47, 0x01, 0x71, 0x00, 0x00, 0x00, 0x00};
    assert(decode(mixed, sizeof mixed, dtcs, 8) == -1);
    // Mensajes de longitud distinta a 7.
    const uint8_t ragged[] = {0x43, 0x01, 0x18, 0x00, 0x00, 0x00, 0x00, 0x43, 0x01};
    assert(decode(ragged, sizeof ragged, dtcs, 8) == -1);
}

static void check_decode_can(void)
{
    char dtcs[8][6];

    const uint8_t one[] = {0x43, 0x01, 0x01, 0x33};
    assert(decode(one, sizeof one, dtcs, 8) == 1 && strcmp(dtcs[0], "P0133") == 0);

    const uint8_t none[] = {0x47, 0x00};
    assert(decode(none, sizeof none, dtcs, 8) == 0);

    // Multimarco ya ensamblado por el ELM327: 5 DTC.
    const uint8_t five[] = {0x4A, 0x05, 0x01, 0x18, 0x03, 0x00, 0x01,
                            0x33, 0x41, 0x23, 0xC1, 0x00};
    assert(decode(five, sizeof five, dtcs, 8) == 5);
    assert(strcmp(dtcs[3], "C0123") == 0 && strcmp(dtcs[4], "U0100") == 0);

    // El número declarado no coincide con los bytes recibidos.
    const uint8_t short_can[] = {0x43, 0x03, 0x01, 0x33};
    assert(decode(short_can, sizeof short_can, dtcs, 8) == -1);

    // 14 bytes que encajan en ambos formatos (CAN con 6 DTC y dos mensajes de
    // línea K): ambiguo, se rechaza en lugar de inventar códigos.
    const uint8_t ambiguous[] = {0x43, 0x06, 0x01, 0x18, 0x01, 0x33, 0x01,
                                 0x43, 0x01, 0x71, 0x00, 0x00, 0x00, 0x00};
    assert(decode(ambiguous, sizeof ambiguous, dtcs, 8) == -1);
}

static void check_decode_invalid(void)
{
    char dtcs[2][6];
    const uint8_t wrong_sid[] = {0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    assert(decode(wrong_sid, sizeof wrong_sid, dtcs, 2) == -1);
    assert(decode(NULL, 3, dtcs, 2) == -1);
    const uint8_t only_sid[] = {0x43};
    assert(decode(only_sid, sizeof only_sid, dtcs, 2) == 0);
}

static int simulated_count(unsigned step, uint8_t service, char out[][6])
{
    uint8_t raw[16];
    size_t len = obd_simulate_dtc_service(step, service, raw, sizeof raw);
    assert(len > 0);
    return decode(raw, len, out, 4);
}

static void check_simulator(void)
{
    char dtcs[4][6];

    // Escenarios de 0, 1 y 3 DTC almacenados en el ciclo de 20 pasos.
    for (unsigned step = 0; step < 40; ++step) {
        unsigned phase = step % 20;
        int expected = phase < 10 ? 0 : phase < 15 ? 1 : 3;
        assert(simulated_count(step, 0x03, dtcs) == expected);
        if (expected > 0) {
            assert(strcmp(dtcs[0], "P0118") == 0);
        }
        if (expected == 3) {
            assert(strcmp(dtcs[1], "P0133") == 0 && strcmp(dtcs[2], "P0300") == 0);
        }
    }

    // Pendiente antes de confirmarse; sin permanentes.
    assert(simulated_count(7, 0x07, dtcs) == 1 && strcmp(dtcs[0], "P0118") == 0);
    assert(simulated_count(2, 0x07, dtcs) == 0);
    assert(simulated_count(17, 0x0A, dtcs) == 0);

    // obd_simulate_dtcs es el servicio 03.
    uint8_t raw[16];
    size_t len = obd_simulate_dtcs(12, raw, sizeof raw);
    assert(decode(raw, len, dtcs, 4) == 1);
    assert(obd_simulate_dtc_service(0, 0x01, raw, sizeof raw) == 0);
    assert(obd_simulate_dtc_service(0, 0x03, raw, 6) == 0); // no cabe
}

// Transporte falso para el monitor: respuestas por servicio y registro de llamadas.
typedef struct {
    const uint8_t *reply[256];
    size_t reply_len[256];
    unsigned calls[256];
} vehicle_t;

static size_t vehicle_request(void *context, uint8_t service, const uint8_t *data,
                              size_t data_len, uint8_t *response, size_t capacity)
{
    vehicle_t *vehicle = context;
    assert(data_len == 0 && data == NULL);
    ++vehicle->calls[service];
    size_t len = vehicle->reply_len[service];
    if (len > capacity) {
        return 0;
    }
    if (len > 0) {
        memcpy(response, vehicle->reply[service], len);
    }
    return len;
}

static void set_reply(vehicle_t *vehicle, uint8_t service, const uint8_t *reply, size_t len)
{
    vehicle->reply[service] = reply;
    vehicle->reply_len[service] = len;
}

static void check_monitor(void)
{
    static const uint8_t stored[] = {0x43, 0x01, 0x18, 0x00, 0x00, 0x00, 0x00};
    static const uint8_t stored_two[] = {0x43, 0x01, 0x18, 0x03, 0x00, 0x00, 0x00};
    static const uint8_t pending[] = {0x47, 0x01, 0x71, 0x00, 0x00, 0x00, 0x00};
    static const uint8_t not_supported[] = {0x7F, 0x0A, 0x11};

    vehicle_t vehicle = {0};
    set_reply(&vehicle, 0x03, stored, sizeof stored);
    set_reply(&vehicle, 0x07, pending, sizeof pending);
    set_reply(&vehicle, 0x0A, not_supported, sizeof not_supported);
    const obd_transport_t transport = {.request = vehicle_request, .context = &vehicle};

    dtc_monitor_t monitor;
    dtc_monitor_init(&monitor, 60000, 5000);
    assert(monitor.stored.state == DTC_LIST_UNKNOWN && monitor.stored.count == 0);

    // Lee al iniciar, aunque el reloj empiece en un valor cualquiera.
    assert(dtc_monitor_poll(&monitor, &transport, 123456));
    assert(vehicle.calls[0x03] == 1 && vehicle.calls[0x07] == 1 && vehicle.calls[0x0A] == 1);
    assert(monitor.stored.state == DTC_LIST_OK && monitor.stored.count == 1);
    assert(strcmp(monitor.stored.codes[0], "P0118") == 0);
    assert(monitor.pending.state == DTC_LIST_OK && monitor.pending.count == 1);
    assert(strcmp(monitor.pending.codes[0], "P0171") == 0);
    assert(monitor.permanent.state == DTC_LIST_UNSUPPORTED && monitor.permanent.count == 0);

    // No en cada muestra: nada hasta que pase el intervalo.
    assert(!dtc_monitor_poll(&monitor, &transport, 123456 + 1000));
    assert(!dtc_monitor_poll(&monitor, &transport, 123456 + 59999));
    assert(vehicle.calls[0x03] == 1);
    set_reply(&vehicle, 0x03, stored_two, sizeof stored_two);
    assert(dtc_monitor_poll(&monitor, &transport, 123456 + 60000));
    assert(vehicle.calls[0x03] == 2 && monitor.stored.count == 2);

    // Falla la lectura de 03: se conservan los últimos DTC y se reintenta antes.
    set_reply(&vehicle, 0x03, NULL, 0);
    uint32_t failed_at = 123456 + 120000;
    assert(dtc_monitor_poll(&monitor, &transport, failed_at));
    assert(monitor.stored.state == DTC_LIST_OK && monitor.stored.count == 2);
    assert(!dtc_monitor_poll(&monitor, &transport, failed_at + 4999));
    set_reply(&vehicle, 0x03, stored, sizeof stored);
    assert(dtc_monitor_poll(&monitor, &transport, failed_at + 5000));
    assert(monitor.stored.count == 1);

    // Respuesta que no se puede decodificar: también se conserva el último valor.
    static const uint8_t garbage[] = {0x43, 0x05, 0x01};
    set_reply(&vehicle, 0x03, garbage, sizeof garbage);
    assert(dtc_monitor_poll(&monitor, &transport, failed_at + 65000));
    assert(monitor.stored.state == DTC_LIST_OK && monitor.stored.count == 1);

    // Si solo fallan 07 o 0A (p. ej. NO DATA en un vehículo antiguo), no se reintenta antes.
    set_reply(&vehicle, 0x03, stored, sizeof stored);
    set_reply(&vehicle, 0x0A, NULL, 0);
    uint32_t t = failed_at + 70000;
    assert(dtc_monitor_poll(&monitor, &transport, t));
    assert(!dtc_monitor_poll(&monitor, &transport, t + 5000));
    assert(dtc_monitor_poll(&monitor, &transport, t + 60000));
    assert(monitor.pending.state == DTC_LIST_OK && monitor.pending.count == 1);

    set_reply(&vehicle, 0x07, NULL, 0);
    t += 60000;
    assert(dtc_monitor_poll(&monitor, &transport, t + 60000));
    assert(monitor.pending.state == DTC_LIST_OK && monitor.pending.count == 1); // conserva
    assert(!dtc_monitor_poll(&monitor, &transport, t + 65000));
}

static void check_monitor_wraparound_and_limits(void)
{
    // Más DTC de los que caben: total informado, count limitado.
    static const uint8_t many[] = {0x43, 0x14, 0x01, 0x01, 0x01, 0x02, 0x01, 0x03, 0x01, 0x04,
                                   0x01, 0x05, 0x01, 0x06, 0x01, 0x07, 0x01, 0x08, 0x01, 0x09,
                                   0x01, 0x10, 0x01, 0x11, 0x01, 0x12, 0x01, 0x13, 0x01, 0x14,
                                   0x01, 0x15, 0x01, 0x16, 0x01, 0x17, 0x01, 0x18, 0x01, 0x19,
                                   0x01, 0x20};
    static const uint8_t empty07[] = {0x47, 0x00};
    static const uint8_t empty0a[] = {0x4A, 0x00};
    vehicle_t vehicle = {0};
    set_reply(&vehicle, 0x03, many, sizeof many);
    set_reply(&vehicle, 0x07, empty07, sizeof empty07);
    set_reply(&vehicle, 0x0A, empty0a, sizeof empty0a);
    const obd_transport_t transport = {.request = vehicle_request, .context = &vehicle};

    dtc_monitor_t monitor;
    dtc_monitor_init(&monitor, 60000, 5000);
    // El contador de milisegundos da la vuelta (uint32_t) entre lecturas.
    uint32_t start = UINT32_MAX - 1000;
    assert(dtc_monitor_poll(&monitor, &transport, start));
    assert(monitor.stored.total == 20 && monitor.stored.count == DTC_MONITOR_MAX_CODES);
    assert(strcmp(monitor.stored.codes[DTC_MONITOR_MAX_CODES - 1], "P0116") == 0);
    assert(!dtc_monitor_poll(&monitor, &transport, start + 30000));
    assert(dtc_monitor_poll(&monitor, &transport, start + 60000));
    assert(vehicle.calls[0x03] == 2);

    // Argumentos inválidos: no lee.
    assert(!dtc_monitor_poll(NULL, &transport, 0));
    assert(!dtc_monitor_poll(&monitor, NULL, 0));
}

// Varias ECU: respuestas por servicio, una tras otra en el mismo arreglo.
typedef struct {
    const uint8_t *bytes;
    size_t lengths[OBD_MAX_ECUS]; // 0 = fin
} answer_t;

static size_t ecus_request(void *context, uint8_t service, const uint8_t *data, size_t data_len,
                           uint8_t *buffer, size_t capacity, obd_reply_t *replies,
                           size_t max_replies)
{
    const answer_t *answers = context; // 03, 07 y 0A
    const answer_t *answer = &answers[service == 0x03 ? 0 : service == 0x07 ? 1 : 2];
    (void)data;
    (void)data_len;
    size_t used = 0;
    size_t count = 0;
    while (count < max_replies && answer->lengths[count] > 0) {
        size_t length = answer->lengths[count];
        assert(used + length <= capacity);
        memcpy(buffer + used, answer->bytes + used, length);
        replies[count] = (obd_reply_t){0x7E8 + (uint32_t)count, used, length};
        used += length;
        ++count;
    }
    return count;
}

static void check_monitor_several_ecus(void)
{
    // 03: motor P0118 y P0171; transmisión P0700 y otra vez P0171. 07: ambas sin DTC.
    // 0A: el motor no lo implementa; la transmisión sí.
    static const uint8_t stored[] = {0x43, 0x02, 0x01, 0x18, 0x01, 0x71,
                                     0x43, 0x02, 0x07, 0x00, 0x01, 0x71};
    static const uint8_t pending[] = {0x47, 0x00, 0x47, 0x00};
    static const uint8_t permanent[] = {0x7F, 0x0A, 0x11, 0x4A, 0x01, 0x07, 0x00};
    answer_t answers[] = {{stored, {6, 6}}, {pending, {2, 2}}, {permanent, {3, 4}}};
    const obd_transport_t transport = {
        .request = vehicle_request, .context = answers, .request_all = ecus_request};

    dtc_monitor_t monitor;
    dtc_monitor_init(&monitor, 60000, 5000);
    assert(dtc_monitor_poll(&monitor, &transport, 0));
    assert(monitor.stored.state == DTC_LIST_OK);
    assert(monitor.stored.count == 3 && monitor.stored.total == 3); // sin repetir P0171
    assert(strcmp(monitor.stored.codes[0], "P0118") == 0);
    assert(strcmp(monitor.stored.codes[1], "P0171") == 0);
    assert(strcmp(monitor.stored.codes[2], "P0700") == 0);
    assert(monitor.pending.state == DTC_LIST_OK && monitor.pending.total == 0);
    assert(monitor.permanent.state == DTC_LIST_OK && monitor.permanent.count == 1);
    assert(strcmp(monitor.permanent.codes[0], "P0700") == 0);

    // Si la respuesta de una no se entiende, la lectura falla: no se informa una lista parcial.
    static const uint8_t garbled[] = {0x43, 0x00, 0x43, 0x05, 0x01};
    answers[0] = (answer_t){garbled, {2, 3}};
    // Ninguna implementa el servicio.
    static const uint8_t refused[] = {0x7F, 0x0A, 0x11, 0x7F, 0x0A, 0x12};
    answers[2] = (answer_t){refused, {3, 3}};
    assert(dtc_monitor_poll(&monitor, &transport, 60000));
    assert(monitor.stored.state == DTC_LIST_OK && monitor.stored.count == 3); // conserva
    assert(monitor.next_due_ms == 65000);
    assert(monitor.permanent.state == DTC_LIST_UNSUPPORTED);
}

int main(void)
{
    check_decode_kline();
    check_decode_can();
    check_decode_invalid();
    check_simulator();
    check_monitor();
    check_monitor_wraparound_and_limits();
    check_monitor_several_ecus();
    return 0;
}
