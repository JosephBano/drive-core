#include "elm327.h"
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

static bool exchange(void *context, const char *command, char *response, size_t capacity)
{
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
        {"ATH0\r", "OK\r>"},
        {"ATSP0\r", "OK\r>"},
        {"010C\r", "SEARCHING...\r41 0C 1A F8\r>"},
        {"010D\r", "410D34\r>"},
        {"0105\r", "41057E\r>"},
    };
    script_t script = {exchanges, sizeof exchanges / sizeof exchanges[0], 0};
    elm327_link_t link = {exchange, &script};
    const obd_transport_t transport = {elm327_request, &link};
    telemetry_sample_t sample;

    assert(elm327_initialize(&link));
    assert(telemetry_collect(&transport, 7, &sample));
    assert(sample.sequence == 7);
    assert(sample.rpm == 1726.0);
    assert(sample.speed_kmh == 52.0);
    assert(sample.coolant_c == 86.0);
    assert(script.next == script.count);
}

static void check_failed_sample(const char *response)
{
    const exchange_t exchanges[] = {
        {"010C\r", "410C1AF8\r>"},
        {"010D\r", response},
    };
    script_t script = {exchanges, sizeof exchanges / sizeof exchanges[0], 0};
    elm327_link_t link = {exchange, &script};
    const obd_transport_t transport = {elm327_request, &link};
    telemetry_sample_t sample = {7, 800.0, 0.0, 70.0};

    assert(!telemetry_collect(&transport, 8, &sample));
    assert(script.next == script.count);
    assert(sample.sequence == 7 && sample.rpm == 800.0);
    assert(sample.speed_kmh == 0.0 && sample.coolant_c == 70.0);
}

static void check_rejected_initialization(void)
{
    const exchange_t exchanges[] = {
        {"ATZ\r", "ELM327 v2.1\r>"},
        {"ATE0\r", "?\r>"},
    };
    script_t script = {exchanges, sizeof exchanges / sizeof exchanges[0], 0};
    const elm327_link_t link = {exchange, &script};

    assert(!elm327_initialize(&link));
    assert(script.next == script.count);
}

int main(void)
{
    unsigned step = 3;
    const obd_transport_t simulated = {obd_simulated_request, &step};
    telemetry_sample_t sample;
    assert(telemetry_collect(&simulated, step, &sample));
    assert(sample.sequence == 3 && sample.rpm == 1400.0);
    assert(sample.speed_kmh == 18.0 && sample.coolant_c == 73.0);

    check_elm327();
    check_rejected_initialization();
    check_failed_sample(NULL);
    check_failed_sample("NO DATA\r>");
    check_failed_sample("410D34\r");
    check_failed_sample("41057E\r>");
    check_failed_sample("410D\r>");
    check_failed_sample("410D34\r410D38\r>");
    check_failed_sample("7F0112\r>");
    return 0;
}
