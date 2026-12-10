#include "obd_client.h"
#include "simulated_vehicle.h"

#include <stdio.h>
#include <string.h>

enum { STEPS = 20, SAMPLE_MS = 1000 };

static int emit_v1(void)
{
    for (unsigned step = 0; step < STEPS; ++step) {
        char line[160];
        if (!telemetry_format_simulated(step, line, sizeof line) || puts(line) == EOF) {
            return 1;
        }
    }
    return 0;
}

// telemetry-v2 con el mismo productor que el firmware. El intervalo de DTC se acorta
// a 5 s para que los 20 pasos recorran los escenarios de 0, 1 y 3 DTC.
static int emit_v2(void)
{
    dtc_monitor_t monitor;
    dtc_monitor_init(&monitor, 5000, 1000);

    for (unsigned step = 0; step < STEPS; ++step) {
        char line[512];
        if (!telemetry_simulate_v2(step, step * SAMPLE_MS, &monitor, NULL, NULL, line,
                                   sizeof line) ||
            puts(line) == EOF) {
            return 1;
        }
    }
    return 0;
}

typedef struct {
    uint32_t now;
    bool failed;
} simulation_clock_t;

static uint32_t now_ms(void *context)
{
    return ((simulation_clock_t *)context)->now;
}

static bool sleep_ms(void *context, uint32_t ms)
{
    ((simulation_clock_t *)context)->now += ms;
    return true;
}

static void ignore_log(void *context, const char *line)
{
    (void)context;
    (void)line;
}

static void emit_line(void *context, const char *line)
{
    if (puts(line) == EOF) {
        ((simulation_clock_t *)context)->failed = true;
    }
}

static void emit_trip_line(void *context, const char *trip_id, bool session, const char *line)
{
    (void)trip_id;
    (void)session;
    emit_line(context, line);
}

static int emit_v3(void)
{
    simulation_clock_t time = {0};
    simulated_vehicle_t vehicle = {.engine_on = true};
    obd_client_t client;
    char line[TELEMETRY_V3_JSON_MAX];
    const obd_client_config_t config = {SAMPLE_MS, 5000, false};
    const obd_client_io_t io = {ignore_log, emit_line, NULL, &time};
    const obd_clock_t clock = {now_ms, sleep_ms, &time};
    const obd_client_v3_t v3 = {
        .device_id = "drivecore-host",
        .firmware = "sim",
        .boot_id = 0,
        .emit = emit_trip_line,
        .buffer = line,
        .size = sizeof line,
    };
    if (!obd_client_init(&client, &config, simulated_vehicle_adapter(&vehicle), clock, io, NULL) ||
        !obd_client_enable_v3(&client, &v3)) {
        return 1;
    }
    for (unsigned step = 0; step < STEPS; ++step) {
        vehicle.step = step;
        bool emitted;
        const uint32_t wait_ms = obd_client_step(&client, &emitted);
        time.now += wait_ms;
        if (!emitted || time.failed) {
            return 1;
        }
    }
    return fflush(stdout) == EOF;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--v2") == 0) {
        return emit_v2();
    }
    if (argc == 2 && strcmp(argv[1], "--v3") == 0) {
        return emit_v3();
    }
    if (argc == 2 && strcmp(argv[1], "--v1") == 0) {
        return emit_v1();
    }
    if (argc != 1) {
        fputs("Uso: simulate [--v1|--v2|--v3]\n", stderr);
        return 2;
    }
    return emit_v1();
}
