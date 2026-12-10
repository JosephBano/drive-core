#include "elm327.h"
#include "gnss.h"
#include "telemetry.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    const char *command;
    const char *response;
} exchange_t;

typedef struct {
    const exchange_t *exchanges;
    size_t count;
    size_t next;
} script_t;

static bool exchange(void *context, const char *command, char *response, size_t capacity,
                     uint32_t timeout_ms)
{
    (void)timeout_ms;
    script_t *script = context;
    assert(script->next < script->count);
    const exchange_t *entry = &script->exchanges[script->next++];
    assert(strcmp(command, entry->command) == 0);
    if (!entry->response) {
        return false;
    }
    int written = snprintf(response, capacity, "%s", entry->response);
    return written >= 0 && (size_t)written < capacity;
}

static void check_elm327(void)
{
    const exchange_t exchanges[] = {
        {"ATZ\r", "ATZ\rELM327 v2.1\r>"},
        {"ATE0\r", "ATE0\rOK\r>"},
        {"ATL0\r", "OK\r>"},
        {"ATS0\r", "OK\r>"},
        {"ATH1\r", "OK\r>"},
        {"010C\r", "SEARCHING...\r84F111410C1AF8E5\r>"},
        {"010D\r", "83F111410D3407\r>"},
        {"0105\r", "83F11141057E49\r>"},
    };
    script_t script = {exchanges, sizeof exchanges / sizeof exchanges[0], 0};
    elm327_link_t link = ELM327_LINK(exchange, &script);
    const obd_transport_t transport = {.request = elm327_request, .context = &link};
    telemetry_sample_t sample;

    assert(elm327_initialize(&link));
    assert(telemetry_collect(&transport, NULL, 7, &sample));
    assert(sample.sequence == 7);
    assert(sample.rpm == 1726.0);
    assert(sample.speed_kmh == 52.0);
    assert(sample.coolant_c == 86.0);
    assert(script.next == script.count);
}

static void check_failed_sample(const char *response)
{
    const exchange_t exchanges[] = {
        {"010C\r", "84F111410C1AF8E5\r>"},
        {"010D\r", response},
    };
    script_t script = {exchanges, sizeof exchanges / sizeof exchanges[0], 0};
    elm327_link_t link = ELM327_LINK(exchange, &script);
    const obd_transport_t transport = {.request = elm327_request, .context = &link};
    telemetry_sample_t sample = {.sequence = 7, .rpm = 800.0, .speed_kmh = 0.0, .coolant_c = 70.0};

    assert(!telemetry_collect(&transport, NULL, 8, &sample));
    assert(script.next == script.count);
    assert(sample.sequence == 7 && sample.rpm == 800.0);
    assert(sample.speed_kmh == 0.0 && sample.coolant_c == 70.0);
}

// Solo se pide lo que el vehículo soporta: sin 05, la muestra queda incompleta y no se puede
// publicar, porque telemetry-v1 y v2 exigen la temperatura.
static void check_unsupported_pid(void)
{
    const exchange_t exchanges[] = {
        {"0100\r", "86F1114100001800005B\r>"}, // 0C y 0D
        {"010C\r", "84F111410C1AF8E5\r>"},
        {"010D\r", "83F111410D3407\r>"},
    };
    script_t script = {exchanges, sizeof exchanges / sizeof exchanges[0], 0};
    elm327_link_t link = ELM327_LINK(exchange, &script);
    const obd_transport_t transport = elm327_transport(&link);
    obd_pids_t pids;
    telemetry_sample_t sample;
    char line[320];

    assert(obd_discover_pids(&transport, &pids) == OBD_OK);
    assert(telemetry_collect(&transport, &pids, 7, &sample));
    assert(script.next == script.count);
    assert(sample.partial && sample.rpm == 1726.0 && sample.speed_kmh == 52.0);
    assert(telemetry_format_json_v2(&sample, "obd2", NULL, NULL, 0, line, sizeof line) == -1);
    assert(telemetry_format_json(&sample, line, sizeof line) == -1);

    // Con todo soportado la muestra es completa.
    unsigned step = 3;
    const obd_transport_t simulated = {.request = obd_simulated_request, .context = &step};
    assert(telemetry_collect(&simulated, NULL, 8, &sample) && !sample.partial);
}

// Transporte que contesta cualquier PID con 10 00 00 00 y cuenta cuántas veces se pidió.
typedef struct {
    unsigned asked[256];
    unsigned total;
    int failing; // PID que no contesta, o -1
} counter_t;

static size_t count_request(void *context, uint8_t service, const uint8_t *data, size_t data_len,
                            uint8_t *response, size_t capacity)
{
    counter_t *c = context;
    assert(service == 0x01 && data_len == 1 && capacity >= 4);
    ++c->asked[data[0]];
    ++c->total;
    if (data[0] == c->failing) {
        return 0;
    }
    const size_t length = capacity < 6 ? capacity : 6;
    memcpy(response, (const uint8_t[]){0x41, data[0], 0x10, 0, 0, 0}, length);
    return length;
}

static obd_pids_t make_pids(const uint8_t *list, size_t count)
{
    obd_pids_t pids;
    memset(&pids, 0, sizeof pids);
    pids.known = pids.complete = true;
    for (size_t i = 0; i < count; ++i) {
        obd_pid_set_add(&pids.all, list[i]);
    }
    return pids;
}

// Los PID lentos se turnan sin alargar la muestra: siempre tres solicitudes.
static void check_rotation(void)
{
    counter_t c = {.failing = -1};
    const obd_transport_t transport = {.request = count_request, .context = &c};
    const uint8_t list[] = {0x04, 0x05, 0x0C, 0x0D, 0x0F, 0x13}; // 13: no está en el catálogo
    const obd_pids_t pids = make_pids(list, sizeof list);
    telemetry_rotation_t rotation;
    telemetry_sample_t sample;

    memset(&rotation, 0, sizeof rotation);
    for (unsigned i = 0; i < 10; ++i) {
        assert(telemetry_collect_rotating(&transport, &pids, &rotation, i, &sample));
        assert(c.total == 3 * (i + 1));
        assert(sample.sequence == i && sample.coolant_c == -24.0 && !sample.partial);
    }
    assert(c.asked[0x0C] == 10 && c.asked[0x0D] == 10);
    assert(c.asked[0x05] == 2); // la primera y cada TELEMETRY_COOLANT_EVERY
    assert(c.asked[0x04] == 4 && c.asked[0x0F] == 4 && c.asked[0x13] == 0);
    assert(rotation.valid[OBD_PARAM_ENGINE_LOAD] && rotation.valid[OBD_PARAM_ENGINE_INTAKE_TEMP]);
    assert(rotation.values[OBD_PARAM_ENGINE_INTAKE_TEMP] == -24.0);
    assert(!rotation.valid[OBD_PARAM_ENGINE_THROTTLE]);
    assert(rotation.cycles == 3);

    // Dar la vuelta cuenta aunque el último fuera FF.
    rotation.next = 0x100;
    unsigned cycles = rotation.cycles;
    rotation.turn = 1; // no toca refrigerante
    assert(telemetry_collect_rotating(&transport, &pids, &rotation, 10, &sample));
    assert(rotation.cycles == cycles + 1);
    rotation.turn = 10;

    // Un PID lento que calla deja de tener valor, pero la muestra sale.
    c.failing = 0x04;
    for (unsigned i = 0; i < 5; ++i) {
        assert(telemetry_collect_rotating(&transport, &pids, &rotation, i, &sample));
    }
    assert(!rotation.valid[OBD_PARAM_ENGINE_LOAD] && rotation.valid[OBD_PARAM_ENGINE_INTAKE_TEMP]);

    // El refrigerante sí es obligatorio: si calla cuando le toca, no hay muestra, y no se
    // sigue publicando el valor viejo.
    c.failing = 0x05;
    for (unsigned i = 0; i < 4; ++i) {
        assert(!telemetry_collect_rotating(&transport, &pids, &rotation, i, &sample));
    }

    // Sin la lista de PIDs, o sin PIDs lentos, es lo de siempre.
    const obd_pids_t basic = make_pids((const uint8_t[]){0x05, 0x0C, 0x0D}, 3);
    const obd_pids_t *cases[] = {NULL, &basic};
    for (size_t k = 0; k < 2; ++k) {
        c = (counter_t){.failing = -1};
        memset(&rotation, 0, sizeof rotation);
        for (unsigned i = 0; i < 7; ++i) {
            assert(telemetry_collect_rotating(&transport, cases[k], &rotation, i, &sample));
        }
        assert(c.asked[0x05] == 7 && c.total == 21);
    }

    // Sin refrigerante: muestra incompleta, pero los lentos se leen igual.
    c = (counter_t){.failing = -1};
    memset(&rotation, 0, sizeof rotation);
    const obd_pids_t no_coolant = make_pids((const uint8_t[]){0x04, 0x0C, 0x0D}, 3);
    assert(telemetry_collect_rotating(&transport, &no_coolant, &rotation, 0, &sample));
    assert(sample.partial && c.asked[0x05] == 0 && c.asked[0x04] == 1);
}

static void check_rejected_initialization(void)
{
    const exchange_t exchanges[] = {
        {"ATZ\r", "ELM327 v2.1\r>"},
        {"ATE0\r", "?\r>"},
    };
    script_t script = {exchanges, sizeof exchanges / sizeof exchanges[0], 0};
    elm327_link_t link = ELM327_LINK(exchange, &script);

    assert(!elm327_initialize(&link));
    assert(script.next == script.count);
}

static void check_v2_format(void)
{
    const telemetry_sample_t sample = {.sequence = 42, .rpm = 2600.0, .speed_kmh = 48.0,
                                       .coolant_c = 85.0};
    const gnss_fix_t fix = {true, 4.711, -74.0721, 47.5};
    const gnss_fix_t no_fix = {false, 1.0, 2.0, 3.0};
    const char dtcs[][6] = {"P0118", "P0133", "U0100"};
    char line[320];

    int written = telemetry_format_json_v2(&sample, "obd2", &fix, dtcs[0], 3, line, sizeof line);
    assert(written > 0 && (size_t)written < sizeof line);
    assert(strcmp(line,
                  "{\"version\":2,\"source\":\"obd2\",\"sequence\":42,\"rpm\":2600.00,"
                  "\"speed_kmh\":48,\"coolant_c\":85,"
                  "\"gnss\":{\"valid\":true,\"lat\":4.711000,\"lon\":-74.072100,\"speed_kmh\":47.5},"
                  "\"dtcs\":[\"P0118\",\"P0133\",\"U0100\"]}") == 0);

    // Sin GNSS ni DTC: valid:false sin coordenadas y lista vacía.
    written = telemetry_format_json_v2(&sample, "simulated", &no_fix, NULL, 0, line, sizeof line);
    assert(written > 0);
    assert(strstr(line, "\"source\":\"simulated\"") != NULL);
    assert(strstr(line, "\"gnss\":{\"valid\":false},\"dtcs\":[]}") != NULL);
    char same[320];
    assert(telemetry_format_json_v2(&sample, "simulated", NULL, NULL, 0, same, sizeof same) ==
           written);
    assert(strcmp(line, same) == 0);

    // Como snprintf: devuelve la longitud necesaria aunque el buffer sea corto.
    char small[40];
    int needed = telemetry_format_json_v2(&sample, "obd2", &fix, dtcs[0], 3, small, sizeof small);
    assert(needed > (int)sizeof small);
    assert(strlen(small) == sizeof small - 1);
    assert(telemetry_format_json_v2(&sample, "obd2", &fix, dtcs[0], 3, NULL, 0) == needed);

    // Voltaje opcional (ATRV): aparece solo si se leyó, y fuera de rango es un error.
    telemetry_sample_t with_battery = sample;
    with_battery.has_battery_v = true;
    with_battery.battery_v = 11.8;
    assert(telemetry_format_json_v2(&with_battery, "obd2", NULL, NULL, 0, line, sizeof line) > 0);
    assert(strstr(line, "\"coolant_c\":85,\"battery_v\":11.8,\"gnss\"") != NULL);
    assert(strstr(same, "battery_v") == NULL);
    with_battery.battery_v = 41.0;
    assert(telemetry_format_json_v2(&with_battery, "obd2", NULL, NULL, 0, line, sizeof line) == -1);

    // Origen fuera del contrato, muestra o DTC ausentes: error.
    assert(telemetry_format_json_v2(&sample, "gps", NULL, NULL, 0, line, sizeof line) == -1);
    assert(telemetry_format_json_v2(NULL, "obd2", NULL, NULL, 0, line, sizeof line) == -1);
    assert(telemetry_format_json_v2(&sample, "obd2", NULL, NULL, 2, line, sizeof line) == -1);
}

static void check_simulated_v2(void)
{
    dtc_monitor_t monitor;
    dtc_monitor_init(&monitor, 5000, 1000);
    telemetry_sample_t sample;
    gnss_fix_t fix;
    char line[512];

    // Paso 15: tres DTC almacenados, GNSS con fix.
    assert(telemetry_simulate_v2(15, 0, &monitor, &sample, &fix, line, sizeof line));
    assert(sample.sequence == 15 && fix.valid);
    assert(sample.has_battery_v && sample.battery_v > 13.5 && sample.battery_v < 14.2);
    assert(strstr(line, "\"dtcs\":[\"P0118\",\"P0133\",\"P0300\"]}") != NULL);
    // Sin releer (no pasó el intervalo) se conservan los DTC aunque el paso no tenga.
    assert(telemetry_simulate_v2(2, 1000, &monitor, NULL, NULL, line, sizeof line));
    assert(strstr(line, "\"P0300\"]}") != NULL);
    // Buffer corto o sin monitor: falla.
    assert(!telemetry_simulate_v2(2, 1000, &monitor, NULL, NULL, line, 40));
    assert(!telemetry_simulate_v2(2, 1000, NULL, NULL, NULL, line, sizeof line));
}

int main(void)
{
    check_v2_format();
    check_simulated_v2();
    unsigned step = 3;
    const obd_transport_t simulated = {.request = obd_simulated_request, .context = &step};
    telemetry_sample_t sample;
    assert(telemetry_collect(&simulated, NULL, step, &sample));
    assert(sample.sequence == 3 && sample.rpm == 1400.0);
    assert(sample.speed_kmh == 18.0 && sample.coolant_c == 73.0);

    check_elm327();
    check_unsupported_pid();
    check_rotation();
    check_rejected_initialization();
    check_failed_sample(NULL);
    check_failed_sample("NO DATA\r>");
    check_failed_sample("83F111410D3407\r");
    check_failed_sample("83F11141057E49\r>");
    check_failed_sample("82F111410DD2\r>");
    check_failed_sample("83F111410D3407\r83F111410D380B\r>");
    check_failed_sample("83F1117F011217\r>");
    return 0;
}
