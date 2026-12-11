// Captura de intercambios crudos con el ELM327 (M3.0).

#include "elm327_adapter.h"
#include "elm327_capture.h"
#include "elm327_fake.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    uint32_t now;
    uint32_t latency_ms;
    const char *response; // NULL = no toca el búfer
    bool ok;
    unsigned lines;
    size_t length;
    char line[ELM327_CAPTURE_LINE_MAX];
} rig_t;

static bool rig_exchange(void *context, const char *command, char *response, size_t capacity,
                         uint32_t timeout_ms)
{
    rig_t *rig = context;
    (void)command;
    (void)timeout_ms;
    rig->now += rig->latency_ms;
    if (rig->response) {
        assert(strlen(rig->response) < capacity);
        strcpy(response, rig->response);
    }
    return rig->ok;
}

static uint32_t rig_now(void *context)
{
    return ((rig_t *)context)->now;
}

static void rig_emit(void *context, const char *line, size_t length)
{
    rig_t *rig = context;
    assert(length < sizeof rig->line);
    memcpy(rig->line, line, length);
    rig->line[length] = '\0';
    rig->length = length;
    ++rig->lines;
}

static elm327_capture_t capture;

static rig_t *start(const char *response, bool ok)
{
    static rig_t rig;
    rig = (rig_t){.now = 1000, .latency_ms = 330, .response = response, .ok = ok};
    const elm327_capture_io_t io = {rig_exchange, &rig, rig_now, &rig, rig_emit, &rig};
    assert(elm327_capture_init(&capture, &io));
    assert(!capture.enabled);
    capture.enabled = true;
    return &rig;
}

static bool send_command(const char *command, char *response, size_t capacity)
{
    return elm327_capture_exchange(&capture, command, response, capacity, 5000);
}

static void expect_status(const char *command, const char *response, const char *status)
{
    rig_t *rig = start(response, true);
    char buffer[ELM327_RESPONSE_SIZE] = "";
    char expected[48];
    snprintf(expected, sizeof expected, "\"status\":\"%s\"}\n", status);
    assert(send_command(command, buffer, sizeof buffer));
    assert(rig->lines == 1);
    assert(rig->length >= strlen(expected));
    assert(strcmp(rig->line + rig->length - strlen(expected), expected) == 0);
}

static void test_line_format(void)
{
    rig_t *rig = start("84F111410C0C961E\r\r>", true);
    char buffer[ELM327_RESPONSE_SIZE] = "";
    assert(send_command("010C\r", buffer, sizeof buffer));
    assert(strcmp(buffer, "84F111410C0C961E\r\r>") == 0);
    assert(strcmp(rig->line,
                  "{\"uptime_ms\":1000,\"latency_ms\":330,\"tx\":\"010C\","
                  "\"rx\":\"84F111410C0C961E\\r\\r>\",\"status\":\"ok\"}\n") == 0);
}

static void test_status(void)
{
    expect_status("010C\r", "84F111410C0C961E\r\r>", "ok");
    expect_status("010C\r", "NO DATA\r\r>", "no_data");
    expect_status("010C\r", "STOPPED\r\r>", "stopped");
    expect_status("010C\r", "SEARCHING...\rUNABLE TO CONNECT\r\r>", "unable_to_connect");
    expect_status("010C\r", "BUS INIT: ...ERROR\r\r>", "bus_error");
    expect_status("010C\r", "?\r\r>", "unknown_command");
    expect_status("010C\r", "HOLA\r\r>", "format");
    expect_status("010C\r", "\r\r>", "empty");
    expect_status("0100\r",
                  "7E8064100BE3EB811\r7E9064100BE3EB811\r7EA064100BE3EB811\r"
                  "7EB064100BE3EB811\r7EC064100BE3EB811\r7ED064100BE3EB811\r"
                  "7EE064100BE3EB811\r7EF064100BE3EB811\r18DAF110064100BE3EB811\r>",
                  "overflow");
    expect_status("ATRV\r", "?\r\r>", "unknown_command");
    expect_status("ATZ\r", "\r\rELM327 v2.3\r\r>", "ok");
    expect_status("atz\r", "\r\rELM327 v2.3\r\r>", "ok");
}

static void test_failed_exchange(void)
{
    rig_t *rig = start("86F1", false);
    char buffer[ELM327_RESPONSE_SIZE] = "";
    assert(!send_command("010C\r", buffer, sizeof buffer));
    assert(strstr(rig->line, "\"rx\":\"86F1\",\"status\":\"no_response\"}\n"));

    // Un enlace caído puede no escribir nada: no se registra lo que había en el búfer.
    rig = start(NULL, false);
    char dirty[16];
    memset(dirty, 'x', sizeof dirty); // sin NUL
    assert(!send_command("010C\r", dirty, sizeof dirty));
    assert(strstr(rig->line, "\"rx\":\"\",\"status\":\"no_response\"}\n"));
}

static void test_escapes(void)
{
    rig_t *rig = start("a\"b\\c\t\xFF\x7F>", true);
    char buffer[ELM327_RESPONSE_SIZE] = "";
    assert(send_command("ATI\r", buffer, sizeof buffer));
    assert(strstr(rig->line, "\"rx\":\"a\\\"b\\\\c\\u0009\\u00FF\\u007F>\""));

    // La respuesta más larga que admite el enlace, con cada byte escapado, cabe entera.
    char longest[ELM327_RESPONSE_SIZE];
    memset(longest, 0xFF, sizeof longest - 1);
    longest[sizeof longest - 1] = '\0';
    rig = start(longest, true);
    assert(send_command("ATI\r", buffer, sizeof buffer));
    assert(rig->lines == 1);
    assert(rig->length > 6 * (sizeof longest - 1));
    assert(strcmp(rig->line + rig->length - 3, "\"}\n") == 0);
}

static void test_disabled(void)
{
    rig_t *rig = start("OK\r\r>", true);
    capture.enabled = false;
    char buffer[ELM327_RESPONSE_SIZE] = "";
    assert(send_command("ATE0\r", buffer, sizeof buffer));
    assert(strcmp(buffer, "OK\r\r>") == 0);
    assert(rig->lines == 0);
}

static void test_clock_wrap(void)
{
    rig_t *rig = start("OK\r\r>", true);
    char buffer[ELM327_RESPONSE_SIZE] = "";
    rig->now = UINT32_MAX - 99;
    assert(send_command("ATE0\r", buffer, sizeof buffer));
    assert(strstr(rig->line, "{\"uptime_ms\":4294967196,\"latency_ms\":330,"));
    rig->now = 1230; // el contador dio la vuelta
    assert(send_command("ATE0\r", buffer, sizeof buffer));
    assert(strstr(rig->line, "{\"uptime_ms\":4294968526,"));
}

static void test_init_rejects_missing_callbacks(void)
{
    const elm327_capture_io_t empty = {0};
    assert(!elm327_capture_init(&capture, &empty));
    assert(!elm327_capture_init(&capture, NULL));
    assert(!elm327_capture_exchange(NULL, "ATZ\r", NULL, 0, 0));
}

// ---- El adaptador se comporta igual con y sin captura ----

static bool fake_exchange(void *context, const char *command, char *response, size_t capacity,
                          uint32_t timeout_ms)
{
    (void)timeout_ms;
    return elm327_fake_reply(context, command, response, capacity);
}

static void test_transparent(void)
{
    rig_t rig = {.now = 5};
    elm327_fake_t fake;
    for (int captured = 0; captured < 2; ++captured) {
        elm327_fake_init(&fake);
        const elm327_capture_io_t io = {fake_exchange, &fake, rig_now, &rig, rig_emit, &rig};
        assert(elm327_capture_init(&capture, &io));
        capture.enabled = true;
        elm327_adapter_t elm;
        vehicle_adapter_t adapter =
            captured ? elm327_adapter_init(&elm, elm327_capture_exchange, &capture)
                     : elm327_adapter_init(&elm, fake_exchange, &fake);
        assert(adapter.ensure(adapter.context, 0, OBD_PROTOCOL_UNKNOWN, NULL) ==
               VEHICLE_CONNECTED);
        uint8_t response[16];
        assert(adapter.transport.request(adapter.transport.context, 0x01,
                                         (const uint8_t[]){0x0C}, 1, response,
                                         sizeof response) == 4);
        assert(response[0] == 0x41 && response[1] == 0x0C);
        assert(!fake.bare_cr_seen);
        // ATZ, ATE0, ATL0, ATS0, ATH1, ATSP0 y 010C.
        assert(rig.lines == (captured ? 7u : 0u));
    }
    // La política de servicios está por encima: lo bloqueado ni se envía ni se captura.
    elm327_link_t link = ELM327_LINK(elm327_capture_exchange, &capture);
    uint8_t response[16];
    assert(elm327_request(&link, 0x04, NULL, 0, response, sizeof response) == 0);
    assert(rig.lines == 7);
}

int main(void)
{
    test_line_format();
    test_status();
    test_failed_exchange();
    test_escapes();
    test_disabled();
    test_clock_wrap();
    test_init_rejects_missing_callbacks();
    test_transparent();
    puts("elm327_capture: OK");
    return 0;
}
