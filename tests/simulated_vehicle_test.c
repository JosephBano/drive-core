#include "obd_client.h"
#include "simulated_vehicle.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    uint32_t now;
    unsigned count;
    char line[512];
    char trip_id[32];
    unsigned sessions;
} capture_t;

static uint32_t now_ms(void *context)
{
    return ((capture_t *)context)->now;
}

static bool sleep_ms(void *context, uint32_t ms)
{
    ((capture_t *)context)->now += ms;
    return true;
}

static void log_line(void *context, const char *line)
{
    (void)context;
    (void)line;
}

static void emit_line(void *context, const char *line)
{
    capture_t *capture = context;
    ++capture->count;
    snprintf(capture->line, sizeof capture->line, "%s", line);
}

static bool cycle(obd_client_t *client, simulated_vehicle_t *vehicle, capture_t *capture)
{
    bool emitted = false;
    vehicle->step = client->sequence;
    uint32_t wait_ms = obd_client_step(client, &emitted);
    capture->now += wait_ms;
    return emitted;
}

static void check_invalid_arguments(void)
{
    const vehicle_adapter_t invalid = simulated_vehicle_adapter(NULL);
    assert(!invalid.ensure && !invalid.transport.request);

    simulated_vehicle_t vehicle = {.engine_on = true};
    const vehicle_adapter_t adapter = simulated_vehicle_adapter(&vehicle);
    assert(!adapter.read_voltage(adapter.context, NULL));
}

static void emit_v3(void *context, const char *trip, bool session, const char *line)
{
    capture_t *capture = context;
    if (session) {
        assert(strstr(line, "\"type\":\"session\""));
        assert(strstr(line, "\"supported_pids\":[\"01:05\",\"01:0C\",\"01:0D\"]"));
        assert(strstr(line, trip) && strcmp(trip, capture->trip_id) != 0);
        snprintf(capture->trip_id, sizeof capture->trip_id, "%s", trip);
        ++capture->sessions;
    } else {
        assert(capture->sessions && strcmp(trip, capture->trip_id) == 0);
        emit_line(context, line);
    }
}

static void check_trips(void)
{
    capture_t capture = {.now = UINT32_MAX - 500};
    simulated_vehicle_t vehicle = {.engine_on = true};
    obd_client_t client;
    const obd_client_config_t config = {1000, 5000, false};
    const obd_clock_t clock = {now_ms, sleep_ms, &capture};
    const obd_client_io_t io = {log_line, emit_line, NULL, &capture};
    char line[TELEMETRY_V3_JSON_MAX];
    const obd_client_v3_t v3 = {
        .device_id = "test", .firmware = "host", .boot_id = 17, .emit = emit_v3,
        .buffer = line, .size = sizeof line,
    };
    assert(obd_client_init(&client, &config, simulated_vehicle_adapter(&vehicle), clock, io, NULL));
    char next[TELEMETRY_TRIP_ID_MAX + 1] = "x";
    assert(!obd_client_trip_id(&client, next) && strcmp(next, "x") == 0); // v2: sin viajes
    assert(obd_client_enable_v3(&client, &v3));
    // Antes de la primera muestra ya se sabe el viaje: la captura empieza al conectar.
    assert(obd_client_trip_id(&client, next));
    assert(strcmp(next, "t0000000000000011-00000000") == 0);
    assert(cycle(&client, &vehicle, &capture));
    assert(capture.sessions == 1 && capture.count == 1);
    assert(strstr(capture.line, "\"sequence\":0"));
    assert(client.uptime_ms >= UINT32_MAX - 500);
    assert(strcmp(capture.trip_id, next) == 0);
    assert(obd_client_trip_id(&client, next) && strcmp(capture.trip_id, next) == 0);
    vehicle.connected = false;
    assert(cycle(&client, &vehicle, &capture));
    assert(capture.sessions == 1 && capture.count == 2);
    assert(strstr(capture.line, "\"sequence\":1"));
    assert(client.uptime_ms > UINT32_MAX);

    vehicle.engine_on = false;
    assert(!cycle(&client, &vehicle, &capture));
    const uint32_t stopped = capture.now;
    while (client.power.state != POWER_SLEEP) {
        assert(!cycle(&client, &vehicle, &capture));
        assert(capture.now - stopped <= client.power.config.confirm_ms + 1000);
    }
    assert(capture.sessions == 1 && capture.count == 2);
    assert(obd_client_trip_id(&client, next));
    assert(strcmp(next, "t0000000000000011-00000001") == 0);
    vehicle.engine_on = true;
    capture.now = client.power.next_voltage_probe_ms;
    assert(!cycle(&client, &vehicle, &capture));
    assert(cycle(&client, &vehicle, &capture));
    assert(capture.sessions == 2 && capture.count == 3);
    assert(strcmp(capture.trip_id, next) == 0);
    assert(strstr(capture.line, "\"sequence\":0"));
}

static void check_v3_validation_preserves_v2(void)
{
    capture_t capture = {0};
    simulated_vehicle_t vehicle = {.engine_on = true};
    obd_client_t client;
    const obd_client_config_t config = {1000, 5000, false};
    const obd_clock_t clock = {now_ms, sleep_ms, &capture};
    const obd_client_io_t io = {log_line, emit_line, NULL, &capture};
    char line[TELEMETRY_V3_JSON_MAX];
    const obd_client_v3_t invalid = {
        .device_id = "test", .firmware = "versi\xc3\xb3n", .boot_id = 17, .emit = emit_v3,
        .buffer = line, .size = sizeof line,
    };
    assert(obd_client_init(&client, &config, simulated_vehicle_adapter(&vehicle), clock, io, NULL));
    assert(!obd_client_enable_v3(&client, &invalid));
    assert(cycle(&client, &vehicle, &capture));
    assert(capture.sessions == 0 && capture.count == 1);
    assert(strstr(capture.line, "\"version\":2"));
}

int main(void)
{
    check_invalid_arguments();
    check_v3_validation_preserves_v2();
    check_trips();
    capture_t capture = {0};
    simulated_vehicle_t vehicle = {.engine_on = true};
    obd_client_t client;
    const obd_client_config_t config = {1000, 5000, false};
    const obd_clock_t clock = {now_ms, sleep_ms, &capture};
    const obd_client_io_t io = {log_line, emit_line, NULL, &capture};
    const vehicle_adapter_t adapter = simulated_vehicle_adapter(&vehicle);
    assert(obd_client_init(&client, &config, adapter, clock, io, NULL));

    assert(cycle(&client, &vehicle, &capture));
    assert(client.connected && client.pids.known);
    assert(client.last_sample.rpm == 800 && client.last_sample.coolant_c == 70);
    assert(client.last_sample.has_battery_v);
    assert(strstr(capture.line, "\"battery_v\":13.6"));
    assert(strstr(capture.line, "\"source\":\"simulated\""));
    assert(strstr(capture.line, "\"sequence\":0"));
    assert(strstr(capture.line, "\"gnss\":{\"valid\":true"));
    assert(strstr(capture.line, "\"dtcs\":[]"));

    for (unsigned step = 1; step <= 14; ++step) {
        assert(cycle(&client, &vehicle, &capture));
    }
    assert(strstr(capture.line, "\"dtcs\":[\"P0118\"]"));
    for (unsigned step = 15; step <= 19; ++step) {
        assert(cycle(&client, &vehicle, &capture));
    }
    assert(strstr(capture.line, "\"dtcs\":[\"P0118\",\"P0133\",\"P0300\"]"));

    vehicle.engine_on = false;
    assert(!cycle(&client, &vehicle, &capture));
    assert(client.power.state == POWER_SUSPECT_OFF);
    const uint32_t stopped_at = capture.now;
    while (client.power.state != POWER_SLEEP) {
        assert(!cycle(&client, &vehicle, &capture));
        assert(capture.now - stopped_at <= client.power.config.confirm_ms + 1000);
    }
    assert(!client.connected && !vehicle.connected);
    const unsigned before_wake = capture.count;
    capture.now = client.power.next_voltage_probe_ms;
    assert(!cycle(&client, &vehicle, &capture));
    assert(client.power.state == POWER_SLEEP);
    assert(capture.count == before_wake);

    vehicle.engine_on = true;
    capture.now = client.power.next_voltage_probe_ms;
    assert(!cycle(&client, &vehicle, &capture));
    assert(client.power.state == POWER_ACTIVE);
    assert(cycle(&client, &vehicle, &capture));
    assert(client.connected && capture.count == before_wake + 1);
    assert(client.last_sample.sequence == before_wake);
    puts("simulated_vehicle_test: OK");
    return 0;
}
