// Pruebas del limitador de cadencia (M0.5, issue #9) con reloj simulado.

#include "dtc_monitor.h"
#include "obd_limiter.h"
#include "obd_policy.h"
#include "telemetry.h"

#include <assert.h>
#include <string.h>

// Reloj simulado: sleep avanza el tiempo; cada solicitud al vehículo tarda RESPONSE_MS.
typedef struct {
    uint32_t now;
    uint32_t slept;
} fake_clock_t;

static uint32_t fake_now(void *context)
{
    return ((fake_clock_t *)context)->now;
}

static bool fake_sleep(void *context, uint32_t ms)
{
    fake_clock_t *clock = context;
    clock->now += ms;
    clock->slept += ms;
    return true;
}

// Espera cancelada (Ctrl+C): vuelve sin dormir.
static bool cancelled_sleep(void *context, uint32_t ms)
{
    (void)context;
    (void)ms;
    return false;
}

enum { RESPONSE_MS = 40, MAX_CALLS = 256 };

// Vehículo falso: responde a 01, 03, 07, 0A y 09 02, y anota cuándo empezó y terminó
// cada solicitud.
typedef struct {
    fake_clock_t *clock;
    uint32_t start[MAX_CALLS];
    uint32_t end[MAX_CALLS];
    unsigned calls;
} vehicle_t;

static size_t vehicle_request(void *context, uint8_t service, const uint8_t *data,
                              size_t data_len, uint8_t *response, size_t capacity)
{
    vehicle_t *vehicle = context;
    assert(vehicle->calls < MAX_CALLS);
    vehicle->start[vehicle->calls] = vehicle->clock->now;
    vehicle->clock->now += RESPONSE_MS;
    vehicle->end[vehicle->calls] = vehicle->clock->now;
    ++vehicle->calls;

    if (service == 0x09) {
        static const uint8_t vin[] = {0x49, 0x02, 0x01, '1', 'D', '4', 'G', 'P', '0', '0', 'R',
                                      '5',  '5',  'B',  '1', '2', '3', '4', '5', '6'};
        assert(capacity >= sizeof vin);
        memcpy(response, vin, sizeof vin);
        return sizeof vin;
    }
    unsigned step = 3;
    return obd_simulated_request(&step, service, data, data_len, response, capacity);
}

static size_t vehicle_request_all(void *context, uint8_t service, const uint8_t *data,
                                  size_t data_len, uint8_t *buffer, size_t capacity,
                                  obd_reply_t *replies, size_t max_replies)
{
    size_t length = vehicle_request(context, service, data, data_len, buffer, capacity);
    assert(max_replies > 0);
    replies[0] = (obd_reply_t){0x7E8, 0, length};
    return length > 0 ? 1 : 0;
}

static void check_request_all(void)
{
    fake_clock_t clock = {1000, 0};
    vehicle_t vehicle = {&clock, {0}, {0}, 0};
    obd_limiter_t limiter;
    const obd_transport_t inner = {.request = vehicle_request, .context = &vehicle,
                                   .request_all = vehicle_request_all};
    const obd_clock_t fake = {fake_now, fake_sleep, &clock};
    assert(obd_limiter_init(&limiter, inner, fake, 60, 4));
    obd_transport_t transport = obd_limiter_transport(&limiter);
    uint8_t buffer[16];
    obd_reply_t replies[OBD_MAX_ECUS];
    size_t count = 0;
    const uint8_t pid = 0x0C;
    for (unsigned i = 0; i < 6; ++i) {
        assert(obd_request_all(&transport, 0x01, &pid, 1, buffer, sizeof buffer, replies,
                               &count) == OBD_OK);
        assert(count == 1 && replies[0].ecu == 0x7E8);
    }
    assert(vehicle.calls == 6);
    for (unsigned i = 1; i < 6; ++i) {
        assert(vehicle.start[i] - vehicle.end[i - 1] >= 60);
    }
    assert(vehicle.start[4] - vehicle.start[0] >= 1000);

    // Si el transporte no distingue ECU, el limitador tampoco.
    const obd_transport_t single = {.request = vehicle_request, .context = &vehicle};
    assert(obd_limiter_init(&limiter, single, fake, 60, 4));
    transport = obd_limiter_transport(&limiter);
    assert(obd_request_all(&transport, 0x01, &pid, 1, buffer, sizeof buffer, replies, &count) ==
           OBD_OK);
    assert(count == 1 && replies[0].ecu == 0);
}

static void check_wait(void)
{
    fake_clock_t clock = {1000, 0};
    vehicle_t vehicle = {&clock, {0}, {0}, 0};
    obd_limiter_t limiter;
    const obd_transport_t inner = {.request = vehicle_request, .context = &vehicle};
    const obd_clock_t fake = {fake_now, fake_sleep, &clock};
    assert(obd_limiter_init(&limiter, inner, fake, 60, 4));

    // Primera solicitud: sin espera.
    assert(obd_limiter_wait_ms(&limiter, clock.now) == 0);
    uint8_t response[8];
    const uint8_t pid = 0x0C;
    const obd_transport_t transport = obd_limiter_transport(&limiter);
    size_t length;
    assert(obd_request(&transport, 0x01, &pid, 1, response, sizeof response, &length) == OBD_OK);
    // P3min desde el final de la respuesta anterior.
    assert(obd_limiter_wait_ms(&limiter, clock.now) == 60);
    assert(obd_limiter_wait_ms(&limiter, clock.now + 59) == 1);
    assert(obd_limiter_wait_ms(&limiter, clock.now + 60) == 0);

    // Argumentos inválidos.
    assert(!obd_limiter_init(&limiter, inner, fake, 60, OBD_LIMITER_MAX_RATE + 1));
    const obd_clock_t no_clock = {NULL, NULL, NULL};
    assert(!obd_limiter_init(&limiter, inner, no_clock, 60, 4));
    assert(!obd_limiter_init(NULL, inner, fake, 60, 4));
}

// Ninguna ruta de código supera la cadencia: telemetría, DTC y VIN pasan por el mismo
// limitador y entre todas respetan el intervalo mínimo y el máximo por segundo.
static void check_all_paths(uint32_t min_interval_ms, unsigned max_per_second)
{
    fake_clock_t clock = {5000, 0};
    vehicle_t vehicle = {&clock, {0}, {0}, 0};
    obd_limiter_t limiter;
    const obd_transport_t inner = {.request = vehicle_request, .context = &vehicle};
    const obd_clock_t fake = {fake_now, fake_sleep, &clock};
    assert(obd_limiter_init(&limiter, inner, fake, min_interval_ms, max_per_second));
    const obd_transport_t transport = obd_limiter_transport(&limiter);

    dtc_monitor_t monitor;
    dtc_monitor_init(&monitor, 2000, 1000);
    char vin[OBD_VIN_LENGTH + 1];
    assert(obd_read_vin(&transport, vin) == OBD_OK);
    for (unsigned sample = 0; sample < 20; ++sample) {
        telemetry_sample_t collected;
        assert(telemetry_collect(&transport, NULL, sample, &collected));
        dtc_monitor_poll(&monitor, &transport, clock.now);
        // Sin espera entre muestras: el limitador es lo único que frena.
    }
    // Un servicio bloqueado no llega al vehículo ni consume cadencia.
    uint8_t response[8];
    size_t length;
    unsigned before = vehicle.calls;
    assert(obd_request(&transport, 0x04, NULL, 0, response, sizeof response, &length) ==
           OBD_ERR_REJECTED);
    assert(vehicle.calls == before);

    assert(vehicle.calls > 60);
    for (unsigned i = 1; i < vehicle.calls; ++i) {
        assert(vehicle.start[i] - vehicle.end[i - 1] >= min_interval_ms);
    }
    if (max_per_second > 0) {
        for (unsigned i = 0; i < vehicle.calls; ++i) {
            unsigned in_window = 0;
            for (unsigned j = i; j < vehicle.calls && vehicle.start[j] - vehicle.start[i] < 1000; ++j) {
                ++in_window;
            }
            assert(in_window <= max_per_second);
        }
    }
    assert(clock.slept > 0);
}

// Más de 24,8 días sin solicitudes (auto estacionado, ESP32 en reposo): la resta con
// signo da la vuelta, pero la siguiente solicitud no debe esperar.
static void check_long_idle(void)
{
    fake_clock_t clock = {1000, 0};
    vehicle_t vehicle = {&clock, {0}, {0}, 0};
    obd_limiter_t limiter;
    const obd_transport_t inner = {.request = vehicle_request, .context = &vehicle};
    const obd_clock_t fake = {fake_now, fake_sleep, &clock};
    assert(obd_limiter_init(&limiter, inner, fake, 60, 4));
    uint8_t response[8];
    const uint8_t pid = 0x0C;
    for (int i = 0; i < 4; ++i) {
        assert(obd_limiter_request(&limiter, 0x01, &pid, 1, response, sizeof response) > 0);
    }
    const uint32_t idle[] = {0x80000000u, 0x80000000u + 500u, 0xFFFFFF00u};
    for (size_t i = 0; i < sizeof idle / sizeof idle[0]; ++i) {
        uint32_t later = clock.now + idle[i];
        assert(obd_limiter_wait_ms(&limiter, later) <= 1000);
    }
    clock.now += 0x80000000u + 500u;
    clock.slept = 0;
    assert(obd_limiter_request(&limiter, 0x01, &pid, 1, response, sizeof response) > 0);
    assert(clock.slept <= 1000);
}

// Si la espera se cancela, no se consulta al vehículo ni se gira en vacío.
static void check_cancelled(void)
{
    fake_clock_t clock = {1000, 0};
    vehicle_t vehicle = {&clock, {0}, {0}, 0};
    obd_limiter_t limiter;
    const obd_transport_t inner = {.request = vehicle_request, .context = &vehicle};
    const obd_clock_t cancelling = {fake_now, cancelled_sleep, &clock};
    assert(obd_limiter_init(&limiter, inner, cancelling, 60, 4));
    uint8_t response[8];
    const uint8_t pid = 0x0C;
    assert(obd_limiter_request(&limiter, 0x01, &pid, 1, response, sizeof response) > 0);
    assert(vehicle.calls == 1);
    assert(!limiter.cancelled);
    // La siguiente debe esperar 60 ms; la espera se cancela y vuelve sin consultar.
    assert(obd_limiter_request(&limiter, 0x01, &pid, 1, response, sizeof response) == 0);
    assert(vehicle.calls == 1);
    assert(limiter.cancelled);
    // Pasado el intervalo no hay espera: se envía y la marca se limpia.
    clock.now += 100;
    assert(obd_limiter_request(&limiter, 0x01, &pid, 1, response, sizeof response) > 0);
    assert(!limiter.cancelled);
}

int main(void)
{
    check_wait();
    check_request_all();
    check_long_idle();
    check_cancelled();
    check_all_paths(OBD_LIMITER_DEFAULT_MIN_INTERVAL_MS, OBD_LIMITER_DEFAULT_MAX_PER_SECOND);
    check_all_paths(55, 0);  // solo P3min de KWP2000
    check_all_paths(0, 3);   // solo el máximo por segundo
    check_all_paths(100, 5); // ambos a la vez
    assert(OBD_LIMITER_DEFAULT_MIN_INTERVAL_MS >= 55);
    return 0;
}
