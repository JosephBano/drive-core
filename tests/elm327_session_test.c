// Pruebas de la sesión ELM327 y de la memoria de protocolos (M0.5, issue #9).

#include "elm327_session.h"
#include "protocol_memory.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

// Enlace con guion: cada comando debe ser el siguiente esperado. reply NULL = sin enlace.
typedef struct {
    const char *command;
    const char *reply;
} step_t;

typedef struct {
    step_t steps[64];
    size_t count;
    size_t next;
} script_t;

static bool script_exchange(void *context, const char *command, char *response, size_t capacity,
                            uint32_t timeout_ms)
{
    (void)timeout_ms;
    script_t *script = context;
    assert(strlen(command) >= 2 && command[0] != '\r');
    assert(script->next < script->count); // sin pasos pendientes: no debe tocar el enlace
    const step_t *step = &script->steps[script->next++];
    assert(strcmp(command, step->command) == 0);
    if (!step->reply) {
        return false;
    }
    int written = snprintf(response, capacity, "%s", step->reply);
    return written >= 0 && (size_t)written < capacity;
}

static void expect(script_t *script, const char *command, const char *reply)
{
    assert(script->count < sizeof script->steps / sizeof script->steps[0]);
    script->steps[script->count++] = (step_t){command, reply};
}

static void expect_init(script_t *script, const char *select)
{
    expect(script, "ATZ\r", "ELM327 v2.3\r\r>");
    expect(script, "ATE0\r", "OK\r\r>");
    expect(script, "ATL0\r", "OK\r\r>");
    expect(script, "ATS0\r", "OK\r\r>");
    expect(script, "ATH1\r", "OK\r\r>");
    expect(script, select, "OK\r\r>");
}

static void expect_dead_adapter(script_t *script)
{
    for (int i = 0; i < ELM327_RESET_ATTEMPTS; ++i) {
        expect(script, "ATZ\r", NULL);
    }
}

static bool sample(elm327_link_t *link, uint8_t pid)
{
    uint8_t response[8];
    return elm327_request(link, 0x01, &pid, 1, response, sizeof response) > 0;
}

static void check_backoff(void)
{
    script_t script = {.count = 0};
    elm327_link_t link = ELM327_LINK(script_exchange, &script);
    elm327_session_t session;
    elm327_session_init(&session, &link, ELM327_PROTOCOL_UNKNOWN, 1000, 8000);

    // Adaptador muerto: cada intento fallido duplica la espera hasta el máximo.
    uint32_t now = 100;
    const uint32_t expected[] = {1000, 2000, 4000, 8000, 8000};
    for (size_t i = 0; i < sizeof expected / sizeof expected[0]; ++i) {
        expect_dead_adapter(&script);
        assert(!elm327_session_ensure(&session, now));
        assert(session.failures == i + 1);
        assert(elm327_session_backoff_ms(&session) == expected[i]);
        assert(session.retry_at_ms == now + expected[i]);
        // Sin martillar: antes de la hora no toca el enlace (el guion está agotado).
        assert(!elm327_session_ensure(&session, now + expected[i] - 1));
        now += expected[i];
    }

    // Vuelve: conecta, y una muestra correcta reinicia la espera.
    expect_init(&script, "ATSP0\r");
    assert(elm327_session_ensure(&session, now));
    assert(session.connected && session.failures == 5);
    expect(&script, "010C\r", "SEARCHING...\r84F111410C0C6241\r\r>");
    assert(sample(&link, 0x0C));
    elm327_session_report(&session, true, now);
    assert(session.failures == 0);
    assert(script.next == script.count);
}

static void check_lost_connection(void)
{
    script_t script = {.count = 0};
    elm327_link_t link = ELM327_LINK(script_exchange, &script);
    elm327_session_t session;
    elm327_session_init(&session, &link, ELM327_PROTOCOL_ISO14230_4_KWP_FAST, 1000, 60000);

    // Con protocolo aprendido usa ATSPA5.
    expect_init(&script, "ATSPA5\r");
    assert(elm327_session_ensure(&session, 0));
    assert(elm327_session_ensure(&session, 10)); // ya conectada: no repite la inicialización

    // NO DATA en un PID no es pérdida de conexión.
    expect(&script, "010C\r", "BUS INIT: ...OK\r84F111410C0C6241\r\r>");
    expect(&script, "01A6\r", "NO DATA\r\r>");
    assert(sample(&link, 0x0C) && !sample(&link, 0xA6));
    elm327_session_report(&session, false, 1000);
    assert(session.connected && session.failures == 0);

    // UNABLE TO CONNECT (p. ej. contacto quitado): desconecta y reintenta más tarde.
    expect(&script, "010C\r", "UNABLE TO CONNECT\r\r>");
    assert(!sample(&link, 0x0C));
    elm327_session_report(&session, false, 2000);
    assert(!session.connected && session.failures == 1 && session.retry_at_ms == 3000);
    assert(!elm327_session_ensure(&session, 2999));

    // BUS ERROR y enlace caído también.
    expect_init(&script, "ATSPA5\r");
    assert(elm327_session_ensure(&session, 3000));
    expect(&script, "010C\r", "BUS ERROR\r\r>");
    assert(!sample(&link, 0x0C));
    elm327_session_report(&session, false, 3500);
    assert(!session.connected && session.failures == 2 && session.retry_at_ms == 5500);

    expect_init(&script, "ATSPA5\r");
    assert(elm327_session_ensure(&session, 5500));
    expect(&script, "010C\r", NULL);
    assert(!sample(&link, 0x0C));
    elm327_session_report(&session, false, 6000);
    assert(!session.connected && session.failures == 3 && session.retry_at_ms == 10000);

    // El adaptador rechaza el protocolo: cuenta como fallo de conexión.
    expect(&script, "ATZ\r", "ELM327 v2.3\r>");
    expect(&script, "ATE0\r", "OK\r>");
    expect(&script, "ATL0\r", "OK\r>");
    expect(&script, "ATS0\r", "OK\r>");
    expect(&script, "ATH1\r", "OK\r>");
    expect(&script, "ATSPA5\r", "?\r>");
    assert(!elm327_session_ensure(&session, 10000));
    assert(session.failures == 4);
    assert(script.next == script.count);
}

static void check_identify(void)
{
    script_t script = {.count = 0};
    elm327_link_t link = ELM327_LINK(script_exchange, &script);
    const obd_transport_t transport = {.request = elm327_request, .context = &link};
    elm327_session_t session;
    elm327_session_init(&session, &link, ELM327_PROTOCOL_UNKNOWN, 1000, 60000);

    expect_init(&script, "ATSP0\r");
    assert(elm327_session_ensure(&session, 0));
    expect(&script, "010C\r", "SEARCHING...\r84F111410C0C6241\r\r>");
    assert(sample(&link, 0x0C));
    elm327_session_report(&session, true, 100);

    // Tras la primera muestra: ATDPN y VIN (línea K).
    expect(&script, "ATDPN\r", "A5\r\r>");
    expect(&script, "0902\r",
           "87F1114902010000003106\r87F11149020244344750E5\r87F11149020330305235BE\r"
           "87F11149020435423132B2\r87F11149020533343536AB\r\r>");
    assert(elm327_session_identify(&session, &transport));
    assert(session.identified && session.protocol == ELM327_PROTOCOL_ISO14230_4_KWP_FAST);
    assert(strcmp(session.vin, "1D4GP00R55B123456") == 0);
    // El protocolo detectado pasa a ser el preferido para reconectar.
    assert(session.preferred == ELM327_PROTOCOL_ISO14230_4_KWP_FAST);
    assert(!elm327_session_identify(&session, &transport)); // solo una vez

    // Al perder la conexión se vuelve a identificar (podría ser otro vehículo).
    expect(&script, "010C\r", NULL);
    assert(!sample(&link, 0x0C));
    elm327_session_report(&session, false, 200);
    assert(!session.identified);
    expect_init(&script, "ATSPA5\r");
    assert(elm327_session_ensure(&session, 1200));
    expect(&script, "ATDPN\r", "A5\r\r>");
    expect(&script, "0902\r", "NO DATA\r\r>");
    assert(elm327_session_identify(&session, &transport));
    assert(session.identified && session.vin[0] == '\0'); // sin VIN: no es error

    // Reposo: suelta la sesión sin espera; al despertar reinicia e identifica de nuevo.
    expect(&script, "010C\r", NULL);
    assert(!sample(&link, 0x0C));
    elm327_session_report(&session, false, 1300);
    assert(session.failures > 0 && session.retry_at_ms > 1301);
    elm327_session_suspend(&session);
    assert(!session.connected && !session.identified && session.failures == 0);
    expect_init(&script, "ATSPA5\r");
    assert(elm327_session_ensure(&session, 1301));

    // Sin conexión no identifica.
    elm327_session_t idle;
    elm327_session_init(&idle, &link, ELM327_PROTOCOL_UNKNOWN, 1000, 60000);
    assert(!elm327_session_identify(&idle, &transport));
    assert(script.next == script.count);
}

static void check_memory(void)
{
    protocol_memory_t memory;
    protocol_memory_init(&memory);
    assert(protocol_memory_preferred(&memory) == ELM327_PROTOCOL_UNKNOWN);

    assert(protocol_memory_remember(&memory, "1D4GP00R55B123456",
                                    ELM327_PROTOCOL_ISO14230_4_KWP_FAST));
    assert(!protocol_memory_remember(&memory, "1D4GP00R55B123456",
                                     ELM327_PROTOCOL_ISO14230_4_KWP_FAST)); // sin cambios
    assert(protocol_memory_preferred(&memory) == ELM327_PROTOCOL_ISO14230_4_KWP_FAST);

    // El más reciente va primero; un vehículo sin VIN ocupa su propia entrada.
    assert(protocol_memory_remember(&memory, "", ELM327_PROTOCOL_ISO15765_4_CAN_11_500));
    assert(protocol_memory_preferred(&memory) == ELM327_PROTOCOL_ISO15765_4_CAN_11_500);
    assert(protocol_memory_remember(&memory, "1D4GP00R55B123456",
                                    ELM327_PROTOCOL_ISO14230_4_KWP_FAST)); // vuelve al frente
    assert(memory.count == 2 && protocol_memory_preferred(&memory) ==
                                    ELM327_PROTOCOL_ISO14230_4_KWP_FAST);

    // Capacidad limitada: se descarta el menos reciente.
    const char *vins[] = {"AAAAAAAAAAAAAAAA1", "AAAAAAAAAAAAAAAA2", "AAAAAAAAAAAAAAAA3",
                          "AAAAAAAAAAAAAAAA4"};
    for (size_t i = 0; i < 4; ++i) {
        assert(protocol_memory_remember(&memory, vins[i], ELM327_PROTOCOL_ISO9141_2));
    }
    assert(memory.count == PROTOCOL_MEMORY_SLOTS);
    assert(strcmp(memory.entries[0].vin, "AAAAAAAAAAAAAAAA4") == 0);
    for (size_t i = 0; i < memory.count; ++i) {
        assert(strcmp(memory.entries[i].vin, "1D4GP00R55B123456") != 0); // descartado
    }
    // Protocolo desconocido o VIN inválido: no se guarda.
    assert(!protocol_memory_remember(&memory, "AAAAAAAAAAAAAAAA1", ELM327_PROTOCOL_UNKNOWN));
    assert(!protocol_memory_remember(&memory, "corto", ELM327_PROTOCOL_ISO9141_2));
    // ISO 3779: sin I, O ni Q; solo mayúsculas.
    assert(!protocol_memory_remember(&memory, "AAAAAAAAAAAAAAAI1", ELM327_PROTOCOL_ISO9141_2));
    assert(!protocol_memory_remember(&memory, "AAAAAAAAAAAAAAAO1", ELM327_PROTOCOL_ISO9141_2));
    assert(!protocol_memory_remember(&memory, "aaaaaaaaaaaaaaaa1", ELM327_PROTOCOL_ISO9141_2));

    // Ida y vuelta en texto (archivo de la herramienta, NVS en el ESP32).
    protocol_memory_init(&memory);
    protocol_memory_remember(&memory, "", ELM327_PROTOCOL_ISO15765_4_CAN_11_500);
    protocol_memory_remember(&memory, "1D4GP00R55B123456", ELM327_PROTOCOL_ISO14230_4_KWP_FAST);
    char text[256];
    int written = protocol_memory_format(&memory, text, sizeof text);
    assert(written > 0 && (size_t)written < sizeof text);
    assert(strcmp(text, "1D4GP00R55B123456 iso14230-4-kwp-fast\n- iso15765-4-can-11-500\n") == 0);
    protocol_memory_t loaded;
    assert(protocol_memory_parse(&loaded, text));
    assert(loaded.count == 2 && memcmp(&loaded.entries, &memory.entries,
                                       sizeof loaded.entries[0] * 2) == 0);

    // Líneas inválidas se ignoran; texto sin ninguna válida no carga nada.
    assert(protocol_memory_parse(&loaded, "basura\nAAAAAAAAAAAAAAAA1 iso9141-2\n- desconocido\n"));
    assert(loaded.count == 1 && loaded.entries[0].protocol == ELM327_PROTOCOL_ISO9141_2);
    // Un VIN repetido: vale la primera línea (la más reciente).
    assert(protocol_memory_parse(&loaded, "AAAAAAAAAAAAAAAA1 iso9141-2\n"
                                          "AAAAAAAAAAAAAAAA1 iso14230-4-kwp-fast\n- iso9141-2\n"));
    assert(loaded.count == 2 && loaded.entries[0].protocol == ELM327_PROTOCOL_ISO9141_2);
    assert(!protocol_memory_parse(&loaded, "AAAAAAAAAAAAAAAI1 iso9141-2\n"));
    assert(!protocol_memory_parse(&loaded, "nada valido\n"));
    assert(loaded.count == 0);
    assert(protocol_memory_format(&memory, text, 10) > 10); // como snprintf
}

int main(void)
{
    assert(elm327_session_lost(NULL)); // sin sesión no hay enlace
    check_backoff();
    check_lost_connection();
    check_identify();
    check_memory();
    return 0;
}
