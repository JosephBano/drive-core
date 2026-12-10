#include "obd_client.h"
#include "simulated_vehicle.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    uint32_t now;
    unsigned count;
    char line[512];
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

int main(void)
{
    check_invalid_arguments();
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
