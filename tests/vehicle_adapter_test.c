// Pruebas del ciclo del dispositivo (obd_client) contra adaptadores que no son ELM327:
// valida que device no depende de elm327 y cubre las funciones opcionales de vehicle_adapter_t.

#include "obd_client.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    uint32_t now;
    bool connected;
    bool stopped;
    bool unavailable;
    bool wait_retry;
    bool link_lost;
    bool fail_request;
    const char *error_text;
    const char *adapter_name;
    obd_protocol_t last_preferred;
    unsigned requests;
    unsigned emitted;
    unsigned identify_calls;
    unsigned suspends;
    unsigned saves;
    unsigned log_count;
    char logs[32][160];
    char json[512];
} bench_t;

static vehicle_connection_t connect_vehicle(void *context, uint32_t now,
                                            obd_protocol_t preferred, uint32_t *retry_ms)
{
    (void)now;
    bench_t *bench = context;
    bench->last_preferred = preferred;
    if (bench->connected) {
        return VEHICLE_READY;
    }
    if (bench->wait_retry) {
        return VEHICLE_WAIT;
    }
    if (bench->unavailable) {
        if (retry_ms) {
            *retry_ms = 2500;
        }
        return VEHICLE_UNAVAILABLE;
    }
    bench->connected = true;
    return VEHICLE_CONNECTED;
}

static void suspend_vehicle(void *context)
{
    bench_t *bench = context;
    bench->connected = false;
    ++bench->suspends;
}

static size_t request(void *context, uint8_t service, const uint8_t *data, size_t data_len,
                      uint8_t *response, size_t capacity)
{
    bench_t *bench = context;
    assert(bench->connected);
    ++bench->requests;
    if (bench->fail_request) {
        return 0;
    }
    unsigned sample = 0;
    size_t length = obd_simulated_request(&sample, service, data, data_len, response, capacity);
    if (bench->stopped && service == 0x01 && data_len == 1 && data[0] == 0x0C && length == 4) {
        response[2] = response[3] = 0;
    }
    return length;
}

// Identificación sin estado propio: obd_client debe invocarla solo una vez por conexión.
static bool identify_vehicle(void *context, const obd_transport_t *transport,
                             vehicle_identity_t *identity)
{
    (void)transport;
    bench_t *bench = context;
    ++bench->identify_calls;
    identity->protocol = OBD_PROTOCOL_ISO15765_4_CAN_11_500;
    memcpy(identity->vin, "1D4GP00R55B123456", OBD_VIN_LENGTH + 1);
    return true;
}

static bool vehicle_lost(void *context)
{
    return ((bench_t *)context)->link_lost;
}

static bool vehicle_name(void *context, char *buffer, size_t capacity)
{
    bench_t *bench = context;
    if (!bench->adapter_name || capacity == 0) {
        return false;
    }
    snprintf(buffer, capacity, "%s", bench->adapter_name);
    return true;
}

static const char *vehicle_error(void *context)
{
    return ((bench_t *)context)->error_text;
}

static uint32_t now_ms(void *context)
{
    return ((bench_t *)context)->now;
}

static bool sleep_ms(void *context, uint32_t ms)
{
    ((bench_t *)context)->now += ms;
    return true;
}

static void emit(void *context, const char *json)
{
    bench_t *bench = context;
    ++bench->emitted;
    snprintf(bench->json, sizeof bench->json, "%s", json);
}

static void log_line(void *context, const char *line)
{
    bench_t *bench = context;
    if (bench->log_count < 32) {
        snprintf(bench->logs[bench->log_count], sizeof bench->logs[0], "%s", line);
    }
    ++bench->log_count;
}

static void save_protocols(void *context, const protocol_memory_t *memory)
{
    (void)memory;
    ++((bench_t *)context)->saves;
}

static bool logged(const bench_t *bench, const char *needle)
{
    for (unsigned i = 0; i < bench->log_count && i < 32; ++i) {
        if (strstr(bench->logs[i], needle)) {
            return true;
        }
    }
    return false;
}

// Adaptador mínimo (solo ensure, suspend y transport; sin voltaje ni callbacks opcionales).
static void check_minimal_adapter(void)
{
    bench_t bench = {0};
    const vehicle_adapter_t adapter = {
        .context = &bench,
        .transport = {.request = request, .context = &bench},
        .ensure = connect_vehicle,
        .suspend = suspend_vehicle,
    };
    const obd_client_config_t config = {1000, 60000, false};
    const obd_clock_t clock = {now_ms, sleep_ms, &bench};
    const obd_client_io_t io = {log_line, emit, NULL, &bench};
    obd_client_t client;
    assert(obd_client_init(&client, &config, adapter, clock, io, NULL));
    assert(!client.connected && !client.identified);
    bench.now += obd_client_step(&client, NULL);
    assert(client.connected && !client.identified);
    assert(bench.emitted == 1 && client.dtc.stored.state == DTC_LIST_OK);
    assert(client.last_sample.rpm > 0 && !client.last_sample.has_battery_v);
    assert(!strstr(bench.json, "battery_v"));

    bench.stopped = true;
    uint32_t stopped_at = bench.now;
    while (client.power.state != POWER_SLEEP) {
        bench.now += obd_client_step(&client, NULL);
        assert(bench.now - stopped_at < 60000);
    }
    assert(!bench.connected && !client.connected);
    unsigned requests = bench.requests;
    bench.now += 10000;
    obd_client_step(&client, NULL);
    assert(bench.requests == requests && client.power.voltage_misses == 0);

    bench.now = client.power.next_obd_probe_ms;
    obd_client_step(&client, NULL);
    assert(bench.requests == requests + 1 && client.power.state == POWER_SLEEP);
    assert(!bench.connected && !client.connected);

    bench.stopped = false;
    bench.now = client.power.next_obd_probe_ms;
    bench.now += obd_client_step(&client, NULL);
    assert(bench.requests == requests + 2 && client.power.state == POWER_ACTIVE);
    assert(bench.connected && client.connected);
    unsigned emitted = bench.emitted;
    obd_client_step(&client, NULL);
    assert(bench.emitted == emitted + 1);
}

// Callbacks opcionales, errores de conexión, memoria de protocolo y pérdida sin report_sample.
static void check_full_custom_adapter(void)
{
    bench_t bench = {0};
    bench.adapter_name = "TWAI\x1b[2J-demo";
    const obd_client_config_t config = {1000, 60000, false};
    const obd_clock_t clock = {now_ms, sleep_ms, &bench};
    const obd_client_io_t io = {log_line, emit, save_protocols, &bench};

    protocol_memory_t seed;
    protocol_memory_init(&seed);
    assert(protocol_memory_remember(&seed, "1D4GP00R55B123456", OBD_PROTOCOL_ISO9141_2));

    // Sin transport.request debe fallar antes de registrar el protocolo aprendido.
    obd_client_t client;
    const vehicle_adapter_t no_transport = {
        .context = &bench,
        .ensure = connect_vehicle,
        .suspend = suspend_vehicle,
    };
    assert(!obd_client_init(&client, &config, no_transport, clock, io, &seed));
    assert(bench.log_count == 0);

    const vehicle_adapter_t adapter = {
        .context = &bench,
        .transport = {.request = request, .context = &bench},
        .ensure = connect_vehicle,
        .suspend = suspend_vehicle,
        .identify = identify_vehicle,
        .lost = vehicle_lost,
        .name = vehicle_name,
        .error = vehicle_error,
    };
    assert(obd_client_init(&client, &config, adapter, clock, io, NULL));

    // VEHICLE_UNAVAILABLE y VEHICLE_WAIT: no conecta ni identifica, registra la espera.
    bench.unavailable = true;
    bench.now += obd_client_step(&client, NULL);
    assert(!client.connected && !client.identified && client.power.silent_count == 1);
    assert(logged(&bench, "Adaptador sin respuesta; reintento en 2500 ms."));
    bench.wait_retry = true;
    bench.now += obd_client_step(&client, NULL);
    assert(!client.connected && client.power.silent_count == 1);

    // Conecta, sanitiza el nombre, identifica una sola vez y guarda el protocolo aprendido.
    bench.unavailable = false;
    bench.wait_retry = false;
    bench.now += obd_client_step(&client, NULL);
    assert(client.connected && client.identified);
    assert(client.identity.protocol == OBD_PROTOCOL_ISO15765_4_CAN_11_500);
    assert(strcmp(client.identity.vin, "1D4GP00R55B123456") == 0);
    assert(bench.identify_calls == 1 && bench.saves == 1);
    assert(logged(&bench, "Adaptador: TWAI?[2J-demo"));

    // Una segunda muestra no vuelve a invocar identify().
    bench.now += obd_client_step(&client, NULL);
    assert(bench.identify_calls == 1 && bench.emitted == 2);

    // Fallo de lectura con error() devolviendo NULL (sin UB): usa el mensaje por defecto.
    bench.fail_request = true;
    bench.error_text = NULL;
    bench.now += obd_client_step(&client, NULL);
    assert(client.connected && logged(&bench, "Aviso: falló la lectura OBD-II (sin muestra)."));

    // Pérdida del enlace sin report_sample: el cliente suspende, limpia estado y reconecta
    // pasando el protocolo aprendido a ensure().
    bench.link_lost = true;
    bench.error_text = "bus caído";
    unsigned suspends = bench.suspends;
    bench.now += obd_client_step(&client, NULL);
    assert(bench.suspends == suspends + 1);
    assert(!bench.connected && !client.connected && !client.identified);
    assert(logged(&bench, "Aviso: falló la lectura OBD-II (bus caído); se reconectará."));

    bench.fail_request = false;
    bench.link_lost = false;
    bench.now += obd_client_step(&client, NULL);
    assert(client.connected && client.identified);
    assert(bench.last_preferred == OBD_PROTOCOL_ISO15765_4_CAN_11_500);
    assert(bench.identify_calls == 2);
}

int main(void)
{
    check_minimal_adapter();
    check_full_custom_adapter();
    puts("vehicle_adapter_test: OK");
    return 0;
}
