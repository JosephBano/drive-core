// Pruebas del cliente OBD y del intercambio por flujo de bytes, contra un ELM327 simulado:
// el mismo camino que el puente de banco (ESP8266) y el firmware del ESP32.

#include "elm327_adapter.h"
#include "elm327_fake.h"
#include "elm327_stream.h"
#include "obd_client.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

// ---- Reloj virtual ----

typedef struct {
    uint32_t now;
} vclock_t;

static uint32_t vclock_now(void *context)
{
    return ((vclock_t *)context)->now;
}

static bool vclock_sleep(void *context, uint32_t ms)
{
    ((vclock_t *)context)->now += ms;
    return true;
}

// ---- Flujo simulado: el adaptador contesta con latencia, byte a byte ----

#define QUEUE_CAP 1024

typedef struct {
    vclock_t *clock;
    elm327_fake_t *fake;
    bool connected;
    bool can_connect;
    unsigned connects;
    unsigned writes;
    char queue[QUEUE_CAP];
    size_t head;
    size_t tail;
    uint32_t ready_at;    // la respuesta empieza a llegar a esta hora
    uint32_t latency_ms;  // demora de cada respuesta
    bool lose_after_half; // el enlace se cae a mitad de la siguiente respuesta
    size_t lose_at;
    uint32_t pending_ms;    // demora de cada línea que sigue a un 7F xx 78
    bool nul_before_prompt; // la siguiente respuesta trae un NUL antes del '>'
} fake_stream_t;

static void push(fake_stream_t *s, const char *text)
{
    for (const char *c = text; *c; ++c) {
        assert(s->tail < QUEUE_CAP);
        s->queue[s->tail++] = *c;
    }
}

static bool fs_connect(void *context)
{
    fake_stream_t *s = context;
    if (!s->connected && s->can_connect) {
        ++s->connects;
        s->connected = true;
    }
    return s->connected;
}

static bool fs_write(void *context, const uint8_t *data, size_t length)
{
    fake_stream_t *s = context;
    if (!s->connected) {
        return false;
    }
    ++s->writes;
    char command[64];
    assert(length < sizeof command);
    memcpy(command, data, length);
    command[length] = '\0';
    char response[512];
    if (elm327_fake_reply(s->fake, command, response, sizeof response)) {
        if (s->lose_after_half) {
            s->lose_at = s->tail + strlen(response) / 2;
        }
        if (s->nul_before_prompt) {
            s->nul_before_prompt = false;
            response[strlen(response) - 1] = '\0';
            push(s, response);
            assert(s->tail < QUEUE_CAP);
            s->queue[s->tail++] = '\0';
            push(s, ">");
        } else {
            push(s, response);
        }
        s->ready_at = s->clock->now + s->latency_ms;
    }
    return true;
}

static int fs_read(void *context, uint32_t timeout_ms)
{
    fake_stream_t *s = context;
    if (!s->connected) {
        return ELM327_STREAM_LOST;
    }
    if (s->lose_after_half && s->head == s->lose_at && s->head < s->tail) {
        s->connected = false;
        s->lose_after_half = false;
        s->head = s->tail = 0;
        return ELM327_STREAM_LOST;
    }
    if (s->head < s->tail) {
        if ((int32_t)(s->ready_at - s->clock->now) > 0) {
            uint32_t wait = s->ready_at - s->clock->now;
            if (wait > timeout_ms) {
                s->clock->now += timeout_ms;
                return ELM327_STREAM_TIMEOUT;
            }
            s->clock->now += wait;
        }
        unsigned char byte = (unsigned char)s->queue[s->head++];
        if (byte == '\r' && s->pending_ms > 0 && s->head >= 3 &&
            memcmp(s->queue + s->head - 3, "78", 2) == 0) {
            s->ready_at = s->clock->now + s->pending_ms;
        }
        if (s->head == s->tail) {
            s->head = s->tail = 0;
        }
        return byte;
    }
    s->clock->now += timeout_ms;
    return ELM327_STREAM_TIMEOUT;
}

static uint32_t fs_now(void *context)
{
    return ((fake_stream_t *)context)->clock->now;
}

static void stream_setup(fake_stream_t *s, elm327_stream_t *stream, vclock_t *clock,
                         elm327_fake_t *fake)
{
    memset(s, 0, sizeof *s);
    s->clock = clock;
    s->fake = fake;
    s->can_connect = true;
    s->latency_ms = 40;
    *stream = (elm327_stream_t){fs_connect, fs_write, fs_read, fs_now, s};
}

static void check_stream(void)
{
    vclock_t clock = {1000};
    elm327_fake_t fake;
    elm327_fake_init(&fake);
    fake_stream_t s;
    elm327_stream_t stream;
    stream_setup(&s, &stream, &clock, &fake);
    char response[64];

    // Respuesta completa hasta el prompt.
    assert(elm327_stream_exchange(&stream, "ATRV\r", response, sizeof response, 2000));
    assert(strcmp(response, "13.8V\r\r>") == 0);
    assert(s.connects == 1);

    // Restos de una respuesta tardía: se descartan antes de enviar.
    push(&s, "410C1AF8\r\r>");
    assert(elm327_stream_exchange(&stream, "ATRV\r", response, sizeof response, 2000));
    assert(strcmp(response, "13.8V\r\r>") == 0);

    // NUL antes del prompt (algunos clones): se ignora.
    s.nul_before_prompt = true;
    fake.voltage_v = 12.4;
    s.latency_ms = 0;
    assert(elm327_stream_exchange(&stream, "ATRV\r", response, sizeof response, 2000));
    assert(strcmp(response, "12.4V\r\r>") == 0);

    // El adaptador no contesta: tiempo agotado, sin pasarse del plazo.
    fake.adapter_on = false;
    uint32_t before = clock.now;
    assert(!elm327_stream_exchange(&stream, "ATRV\r", response, sizeof response, 2000));
    assert(clock.now - before >= 2000 && clock.now - before < 2100);
    fake.adapter_on = true;

    // Respuesta más larga que el buffer.
    assert(!elm327_stream_exchange(&stream, "0902\r", response, 16, 5000));

    // El enlace se cae a mitad de la respuesta; el siguiente intercambio reconecta.
    s.lose_after_half = true;
    assert(!elm327_stream_exchange(&stream, "ATRV\r", response, sizeof response, 2000));
    assert(!s.connected);
    assert(elm327_stream_exchange(&stream, "ATRV\r", response, sizeof response, 2000));
    assert(s.connects == 2);

    // Sin conexión posible: no escribe nada.
    s.connected = false;
    s.can_connect = false;
    unsigned writes = s.writes;
    assert(!elm327_stream_exchange(&stream, "ATRV\r", response, sizeof response, 2000));
    assert(s.writes == writes);
    s.can_connect = true;

    // Nunca un comando vacío ni un CR suelto.
    assert(!elm327_stream_exchange(&stream, "\r", response, sizeof response, 2000));
    assert(!elm327_stream_exchange(&stream, "", response, sizeof response, 2000));
    assert(!elm327_stream_exchange(&stream, " \r", response, sizeof response, 2000));
    assert(!elm327_stream_exchange(&stream, "\t\r", response, sizeof response, 2000));
    assert(s.writes == writes);
    assert(!fake.bare_cr_seen);

    // Argumentos inválidos.
    assert(!elm327_stream_exchange(NULL, "ATRV\r", response, sizeof response, 2000));
    assert(!elm327_stream_exchange(&stream, "ATRV\r", response, 1, 2000));
}

// ---- Cliente ----

typedef struct {
    char logs[64][160];
    unsigned log_count;
    char last_json[1024];
    unsigned emitted;
    unsigned saves;
    char saved[256];
} capture_t;

static void cap_log(void *context, const char *text)
{
    capture_t *c = context;
    snprintf(c->logs[c->log_count % 64], sizeof c->logs[0], "%s", text);
    ++c->log_count;
}

static void cap_emit(void *context, const char *json)
{
    capture_t *c = context;
    snprintf(c->last_json, sizeof c->last_json, "%s", json);
    ++c->emitted;
}

static void cap_save(void *context, const protocol_memory_t *memory)
{
    capture_t *c = context;
    ++c->saves;
    protocol_memory_format(memory, c->saved, sizeof c->saved);
}

static bool logged(const capture_t *c, const char *needle)
{
    unsigned first = c->log_count > 64 ? c->log_count - 64 : 0;
    for (unsigned i = first; i < c->log_count; ++i) {
        if (strstr(c->logs[i % 64], needle)) {
            return true;
        }
    }
    return false;
}

static void run_for(obd_client_t *client, vclock_t *clock, uint32_t ms)
{
    uint32_t end = clock->now + ms;
    while ((int32_t)(end - clock->now) > 0) {
        uint32_t wait = obd_client_step(client, NULL);
        clock->now += wait;
    }
}

static void check_client(void)
{
    vclock_t clock = {5000};
    elm327_fake_t fake;
    elm327_fake_init(&fake);
    fake_stream_t s;
    elm327_stream_t stream;
    stream_setup(&s, &stream, &clock, &fake);
    capture_t cap;
    memset(&cap, 0, sizeof cap);

    static obd_client_t client;
    elm327_adapter_t elm;
    const obd_client_config_t config = {1000, 60000, false};
    const obd_clock_t vclock = {vclock_now, vclock_sleep, &clock};
    const obd_client_io_t io = {cap_log, cap_emit, cap_save, &cap};
    assert(!obd_client_init(&client, &config, (vehicle_adapter_t){0}, vclock, io, NULL));
    assert(!obd_client_init(&client, &config,
                            elm327_adapter_init(NULL, elm327_stream_exchange, &stream), vclock, io,
                            NULL));
    assert(!obd_client_init(&client, &config, elm327_adapter_init(&elm, NULL, &stream), vclock, io,
                            NULL));
    const vehicle_adapter_t adapter = elm327_adapter_init(&elm, elm327_stream_exchange, &stream);
    assert(obd_client_init(&client, &config, adapter, vclock, io, NULL));

    // Motor en marcha: conecta, identifica, lee DTC y emite telemetry-v2.
    bool emitted = false;
    clock.now += obd_client_step(&client, &emitted);
    assert(emitted && cap.emitted == 1);
    assert(client.connected && client.identified);
    assert(client.identity.protocol == OBD_PROTOCOL_ISO14230_4_KWP_FAST);
    assert(strcmp(client.identity.vin, ELM327_FAKE_VIN) == 0);
    assert(fake.resets == 1);
    assert(logged(&cap, "Adaptador: ELM327 v1.5"));
    assert(logged(&cap, "Protocolo: iso14230-4-kwp-fast (KWPF)"));
    assert(logged(&cap, "VIN:       " ELM327_FAKE_VIN));
    assert(logged(&cap, "DTC almacenados (03)  ninguno"));
    // Descubre los PIDs al conectar, antes de la primera muestra.
    assert(logged(&cap, "PID soportados (ECU 11): 01 03 04 05 06 07 0B 0C 0D 0E 0F 11 13 14 15 1C"));
    assert(logged(&cap, "PID soportados (ECU 11): 21 22"));
    assert(client.pids.known && client.pids.complete);
    assert(cap.saves == 1);
    assert(strcmp(cap.saved, ELM327_FAKE_VIN " iso14230-4-kwp-fast\n") == 0);
    assert(strstr(cap.last_json, "\"source\":\"obd2\""));
    assert(strstr(cap.last_json, "\"rpm\":800"));
    assert(strstr(cap.last_json, "\"battery_v\":13.8"));
    assert(client.last_sample.rpm == 800.0 && client.last_sample.has_battery_v);
    assert(client.last_sample.battery_v > 13.79 && client.last_sample.battery_v < 13.81);

    run_for(&client, &clock, 10000);
    assert(cap.emitted >= 9 && cap.emitted <= 11);
    assert(cap.saves == 1); // el protocolo no cambió
    assert(fake.pid_requests[0x00] == 1 && fake.pid_requests[0x20] == 1); // una vez por conexión
    assert(client.power.state == POWER_ACTIVE);

    // Los demás PID del catálogo se turnan y se registran al completar la primera vuelta.
    run_for(&client, &clock, 10000);
    const uint8_t slow[] = {0x01, 0x04, 0x06, 0x07, 0x0B, 0x0E, 0x0F, 0x11};
    for (size_t i = 0; i < sizeof slow; ++i) {
        assert(fake.pid_requests[slow[i]] >= 1 && fake.pid_requests[slow[i]] <= 3);
    }
    assert(fake.pid_requests[0x05] >= 3 && fake.pid_requests[0x05] <= 6);
    assert(fake.pid_requests[0x13] == 0); // no está en el catálogo
    assert(logged(&cap, "engine.intake_temp=55"));
    assert(logged(&cap, "fuel.trim_long_bank1=-7.03"));
    assert(logged(&cap, "obd.monitor_status.mil=0"));

    // Llave quitada: el bus calla y la batería queda en reposo. Duerme en ~30 s.
    fake.ecu_on = false;
    fake.voltage_v = 12.2;
    uint32_t key_off = clock.now;
    while (client.power.state != POWER_SLEEP) {
        clock.now += obd_client_step(&client, NULL);
        assert(clock.now - key_off < 60000);
    }
    assert(logged(&cap, "Estado: sospecha de apagado -> reposo"));
    assert(!elm.session.connected && !client.connected && !client.identified);

    // En reposo no hay solicitudes al bus, solo ATRV.
    unsigned bus = fake.bus_requests;
    unsigned reads = fake.voltage_reads;
    run_for(&client, &clock, 600000);
    assert(fake.bus_requests == bus);
    assert(fake.voltage_reads - reads >= 55 && fake.voltage_reads - reads <= 61);
    assert(client.power.state == POWER_SLEEP);

    // Arranque: el voltaje sube, despierta, reinicia el adaptador y vuelve a emitir.
    fake.ecu_on = true;
    fake.voltage_v = 13.8;
    unsigned resets = fake.resets;
    unsigned before = cap.emitted;
    run_for(&client, &clock, 15000);
    assert(client.power.state == POWER_ACTIVE);
    assert(logged(&cap, "Estado: reposo -> activo"));
    assert(fake.resets == resets + 1);
    assert(cap.emitted > before);
    assert(fake.pid_requests[0x00] == 2); // al despertar podría ser otro vehículo

    // Adaptador apagado: reintentos con espera creciente, sin emitir.
    fake.adapter_on = false;
    before = cap.emitted;
    run_for(&client, &clock, 20000);
    assert(cap.emitted == before);
    assert(logged(&cap, "Adaptador sin respuesta; reintento en"));
    assert(elm.session.failures >= 2);

    // Vuelve: reconecta y emite.
    fake.adapter_on = true;
    run_for(&client, &clock, 70000);
    assert(cap.emitted > before);
    assert(elm.session.connected && client.connected && client.identified);
    assert(!fake.bare_cr_seen);

    // ensure() admite retry_ms == NULL e identify() admite identity == NULL.
    fake.adapter_on = false;
    elm327_adapter_t probe;
    vehicle_adapter_t probe_adapter = elm327_adapter_init(&probe, elm327_stream_exchange, &stream);
    assert(probe_adapter.ensure(probe_adapter.context, clock.now, OBD_PROTOCOL_UNKNOWN, NULL) ==
           VEHICLE_UNAVAILABLE);
    assert(!probe_adapter.identify(probe_adapter.context, &client.transport, NULL));
}

// Protocolo aprendido: se prueba primero (ATSPA5).
static unsigned spa5_seen;

static bool spy_exchange(void *context, const char *command, char *response, size_t capacity,
                         uint32_t timeout_ms)
{
    if (strcmp(command, "ATSPA5\r") == 0) {
        ++spa5_seen;
    }
    return elm327_stream_exchange(context, command, response, capacity, timeout_ms);
}

static void check_learned_protocol(void)
{
    vclock_t clock = {0};
    elm327_fake_t fake;
    elm327_fake_init(&fake);
    fake_stream_t s;
    elm327_stream_t stream;
    stream_setup(&s, &stream, &clock, &fake);
    capture_t cap;
    memset(&cap, 0, sizeof cap);
    protocol_memory_t memory;
    assert(protocol_memory_parse(&memory, ELM327_FAKE_VIN " iso14230-4-kwp-fast\n"));

    static obd_client_t client;
    elm327_adapter_t elm;
    const obd_client_config_t config = {1000, 60000, true};
    const obd_clock_t vclock = {vclock_now, vclock_sleep, &clock};
    const obd_client_io_t io = {cap_log, cap_emit, NULL, &cap};
    const vehicle_adapter_t adapter = elm327_adapter_init(&elm, spy_exchange, &stream);
    assert(obd_client_init(&client, &config, adapter, vclock, io, &memory));
    assert(logged(&cap, "Protocolo aprendido: iso14230-4-kwp-fast"));
    bool emitted = false;
    obd_client_step(&client, &emitted);
    assert(emitted && spa5_seen == 1);
}

// Corte del enlace de 90 s con el motor en marcha y un alternador que no pasa de 12,6 V
// (Aveo, 2026-12-09): debe volver a leer en cuanto el adaptador regresa.
static void check_link_outage(void)
{
    vclock_t clock = {5000};
    elm327_fake_t fake;
    elm327_fake_init(&fake);
    fake.voltage_v = 12.6;
    fake_stream_t s;
    elm327_stream_t stream;
    stream_setup(&s, &stream, &clock, &fake);
    capture_t cap;
    memset(&cap, 0, sizeof cap);
    static obd_client_t client;
    elm327_adapter_t elm;
    const obd_client_config_t config = {1000, 60000, false};
    const obd_clock_t vclock = {vclock_now, vclock_sleep, &clock};
    const obd_client_io_t io = {cap_log, cap_emit, NULL, &cap};
    const vehicle_adapter_t adapter = elm327_adapter_init(&elm, elm327_stream_exchange, &stream);
    assert(obd_client_init(&client, &config, adapter, vclock, io, NULL));
    run_for(&client, &clock, 20000);

    fake.adapter_on = false;
    s.connected = false;
    s.can_connect = false;
    run_for(&client, &clock, 90000);
    assert(client.power.state == POWER_SLEEP);

    fake.adapter_on = true;
    s.can_connect = true;
    fake.voltage_v = 12.5;
    unsigned before = cap.emitted;
    uint32_t back = clock.now;
    while (client.power.state != POWER_ACTIVE) {
        clock.now += obd_client_step(&client, NULL);
        // El siguiente ATRV (espaciado hasta 30 s mientras faltó el adaptador) y una consulta.
        assert(clock.now - back < client.power.config.voltage_probe_max_ms + 5000);
    }
    run_for(&client, &clock, 5000);
    assert(cap.emitted > before);
}

// Un error de bus desconecta la sesión mientras ATRV sigue respondiendo; luego cae el
// adaptador y el cliente entra en reposo sin poder conectar. Si el adaptador vuelve antes
// del primer ATRV de reposo, con el motor en marcha y 12,5 V, debe despertar: los intentos
// fallidos de conectar cuentan también como voltaje sin respuesta.
static void check_outage_after_bus_error(void)
{
    vclock_t clock = {5000};
    elm327_fake_t fake;
    elm327_fake_init(&fake);
    fake.voltage_v = 12.6;
    fake_stream_t s;
    elm327_stream_t stream;
    stream_setup(&s, &stream, &clock, &fake);
    capture_t cap;
    memset(&cap, 0, sizeof cap);
    static obd_client_t client;
    elm327_adapter_t elm;
    const obd_client_config_t config = {1000, 60000, false};
    const obd_clock_t vclock = {vclock_now, vclock_sleep, &clock};
    const obd_client_io_t io = {cap_log, cap_emit, NULL, &cap};
    const vehicle_adapter_t adapter = elm327_adapter_init(&elm, elm327_stream_exchange, &stream);
    assert(obd_client_init(&client, &config, adapter, vclock, io, NULL));
    run_for(&client, &clock, 5000);

    fake.bus_error = true;
    while (elm.session.connected) {
        clock.now += obd_client_step(&client, NULL);
    }
    fake.bus_error = false;
    fake.adapter_on = false;
    s.connected = false;
    s.can_connect = false;
    uint32_t lost = clock.now;
    while (client.power.state != POWER_SLEEP) {
        clock.now += obd_client_step(&client, NULL);
        assert(clock.now - lost < 120000);
    }

    fake.adapter_on = true;
    s.can_connect = true;
    fake.voltage_v = 12.5;
    uint32_t back = clock.now;
    while (client.power.state != POWER_ACTIVE) {
        clock.now += obd_client_step(&client, NULL);
        assert(clock.now - back < 15000); // el primer ATRV de reposo y una consulta de RPM
    }
}

// Un sondeo de RPM en reposo que no despierta deja la sesión suspendida: al despertar se
// reinicia el adaptador (ATZ) como tras cualquier reposo.
static void check_probe_keeps_suspended(void)
{
    vclock_t clock = {5000};
    elm327_fake_t fake;
    elm327_fake_init(&fake);
    fake.has_voltage = false; // sin ATRV: el reposo sondea RPM
    fake_stream_t s;
    elm327_stream_t stream;
    stream_setup(&s, &stream, &clock, &fake);
    capture_t cap;
    memset(&cap, 0, sizeof cap);
    static obd_client_t client;
    elm327_adapter_t elm;
    const obd_client_config_t config = {1000, 60000, false};
    const obd_clock_t vclock = {vclock_now, vclock_sleep, &clock};
    const obd_client_io_t io = {cap_log, cap_emit, NULL, &cap};
    const vehicle_adapter_t adapter = elm327_adapter_init(&elm, elm327_stream_exchange, &stream);
    assert(obd_client_init(&client, &config, adapter, vclock, io, NULL));
    run_for(&client, &clock, 3000);
    fake.rpm = 0.0;
    uint32_t off = clock.now;
    while (client.power.state != POWER_SLEEP) {
        clock.now += obd_client_step(&client, NULL);
        assert(clock.now - off < 120000);
    }
    unsigned requests = fake.bus_requests;
    run_for(&client, &clock, client.power.config.obd_probe_ms + 1000);
    assert(fake.bus_requests == requests + 1); // un solo sondeo de RPM
    assert(client.power.state == POWER_SLEEP);
    assert(!elm.session.connected);
}

// Ctrl+C a mitad de una muestra: el limitador cancela la espera. No es un fallo del
// vehículo: ni aviso, ni silencio para el monitor de reposo, ni desconexión.
static bool stop_requested;
static const elm327_fake_t *stop_fake; // corta tras la velocidad número stop_at_speed
static unsigned stop_at_speed;

static bool stoppable_sleep(void *context, uint32_t ms)
{
    ((vclock_t *)context)->now += ms;
    return !stop_requested && !(stop_fake && stop_fake->pid_requests[0x0D] >= stop_at_speed);
}

static void check_cancelled_sample(void)
{
    vclock_t clock = {5000};
    elm327_fake_t fake;
    elm327_fake_init(&fake);
    fake_stream_t s;
    elm327_stream_t stream;
    stream_setup(&s, &stream, &clock, &fake);
    capture_t cap;
    memset(&cap, 0, sizeof cap);
    static obd_client_t client;
    elm327_adapter_t elm;
    const obd_client_config_t config = {1000, 60000, false};
    const obd_clock_t clock_fns = {vclock_now, stoppable_sleep, &clock};
    const obd_client_io_t io = {cap_log, cap_emit, NULL, &cap};
    const vehicle_adapter_t adapter = elm327_adapter_init(&elm, elm327_stream_exchange, &stream);
    assert(obd_client_init(&client, &config, adapter, clock_fns, io, NULL));
    run_for(&client, &clock, 3000);
    unsigned logs = cap.log_count;
    stop_requested = true;
    clock.now += obd_client_step(&client, NULL);
    stop_requested = false;
    assert(cap.log_count == logs);
    assert(client.power.state == POWER_ACTIVE);
    assert(client.power.silent_count == 0);
    assert(elm.session.connected);
}

// Preparación común: cliente recién iniciado contra un ELM327 simulado.
typedef struct {
    vclock_t clock;
    elm327_fake_t fake;
    fake_stream_t stream;
    elm327_stream_t io;
    capture_t cap;
    obd_client_t client;
    elm327_adapter_t elm;
} bench_t;

static void bench_start(bench_t *b)
{
    memset(b, 0, sizeof *b);
    b->clock.now = 5000;
    elm327_fake_init(&b->fake);
    stream_setup(&b->stream, &b->io, &b->clock, &b->fake);
    const obd_client_config_t config = {1000, 60000, false};
    const obd_clock_t clock = {vclock_now, stoppable_sleep, &b->clock};
    const obd_client_io_t io = {cap_log, cap_emit, NULL, &b->cap};
    const vehicle_adapter_t adapter = elm327_adapter_init(&b->elm, elm327_stream_exchange, &b->io);
    assert(obd_client_init(&b->client, &config, adapter, clock, io, NULL));
}

static bench_t bench;

// El vehículo no informa la temperatura: no se le pide. telemetry-v2 la exige, así que no se
// emite nada, pero el vehículo se identifica y no se toma por apagado.
static void check_unsupported_pid(void)
{
    bench_start(&bench);
    bench.fake.masks[0] = "410000180000"; // 0C y 0D
    run_for(&bench.client, &bench.clock, 40000);
    assert(bench.client.pids.known && bench.client.pids.complete);
    assert(bench.fake.pid_requests[0x05] == 0);
    assert(bench.fake.pid_requests[0x0C] >= 35 && bench.fake.pid_requests[0x0D] >= 35);
    assert(bench.cap.emitted == 0);
    assert(bench.client.power.state == POWER_ACTIVE);
    assert(logged(&bench.cap, "VIN:       " ELM327_FAKE_VIN));
    assert(logged(&bench.cap, "no informa velocidad o temperatura"));
    unsigned logs = bench.cap.log_count;
    run_for(&bench.client, &bench.clock, 5000);
    assert(bench.cap.log_count == logs); // el aviso sale una vez
}

static bool bench_gnss(void *context, gnss_fix_t *fix)
{
    *fix = *(const gnss_fix_t *)context;
    return fix->valid;
}

static char v3_json[TELEMETRY_V3_JSON_MAX];

static void cap_emit_trip(void *context, const char *trip_id, bool session, const char *json)
{
    (void)trip_id;
    if (!session) {
        cap_emit(context, json);
    }
}

// Con un vehículo real, la posición es la del receptor, y se retira cuando este la pierde.
static void check_gnss(bool v3)
{
    static const obd_client_v3_t v3_config = {
        .device_id = "bench", .firmware = "test", .boot_id = 1, .emit = cap_emit_trip,
        .buffer = v3_json, .size = sizeof v3_json,
    };
    gnss_fix_t fix = {true, 4.711, -74.0721, 36.0};
    bench_start(&bench);
    if (v3) {
        assert(obd_client_enable_v3(&bench.client, &v3_config));
    }
    run_for(&bench.client, &bench.clock, 2000);
    assert(strstr(bench.cap.last_json, "\"gnss\":{\"valid\":false}")); // sin receptor

    obd_client_set_gnss(&bench.client, bench_gnss, &fix);
    run_for(&bench.client, &bench.clock, 2000);
    assert(strstr(bench.cap.last_json, v3 ? "\"version\":3" : "\"version\":2"));
    assert(strstr(bench.cap.last_json, "\"gnss\":{\"valid\":true,\"lat\":4.711"));
    assert(strstr(bench.cap.last_json, "\"lon\":-74.0721"));
    assert(strstr(bench.cap.last_json, "\"speed_kmh\":36.0"));

    const unsigned emitted = bench.cap.emitted;
    fix.valid = false;
    run_for(&bench.client, &bench.clock, 2000);
    assert(bench.cap.emitted > emitted);
    assert(strstr(bench.cap.last_json, "\"gnss\":{\"valid\":false}"));
}

// El vehículo no contesta las máscaras: se pide todo, como antes, sin insistir.
static void check_unknown_pids(void)
{
    bench_start(&bench);
    bench.fake.masks[0] = NULL;
    run_for(&bench.client, &bench.clock, 10000);
    assert(!bench.client.pids.known);
    assert(bench.cap.emitted >= 9);
    assert(bench.fake.pid_requests[0x00] == 1);
    assert(logged(&bench.cap, "PID soportados: desconocidos"));
}

// Conecta con la llave quitada (NO DATA) y enseguida la ponen: los descubre entonces.
static void check_discover_after_silence(void)
{
    bench_start(&bench);
    bench.fake.ecu_on = false;
    bench.fake.voltage_v = 12.2;
    run_for(&bench.client, &bench.clock, 3000);
    assert(!bench.client.pids.known && bench.cap.emitted == 0);
    bench.fake.ecu_on = true;
    run_for(&bench.client, &bench.clock, 3000);
    assert(bench.client.pids.known && bench.cap.emitted > 0);
}

// Si el bus no responde al descubrir, no se insiste con la muestra: cada intento puede
// tardar 7 s en el Aveo.
static void check_bus_error_on_discovery(void)
{
    bench_start(&bench);
    bench.fake.bus_error = true;
    obd_client_step(&bench.client, NULL);
    assert(bench.fake.bus_requests == 1);
    assert(!bench.elm.session.connected && bench.elm.session.failures == 1);
    assert(bench.client.power.silent_count == 1);
    bench.fake.bus_error = false;
    run_for(&bench.client, &bench.clock, 5000);
    assert(bench.client.pids.known && bench.cap.emitted > 0);
}

// Otro vehículo al reconectar: la lista anterior no vale.
static void check_rediscover_on_reconnect(void)
{
    bench_start(&bench);
    run_for(&bench.client, &bench.clock, 3000);
    assert(obd_pid_supported(&bench.client.pids, 0x1C));
    bench.fake.bus_error = true;
    while (bench.elm.session.connected) {
        bench.clock.now += obd_client_step(&bench.client, NULL);
    }
    bench.fake.bus_error = false;
    bench.fake.masks[0] = "410008180000"; // 05, 0C y 0D
    run_for(&bench.client, &bench.clock, 5000);
    assert(bench.client.pids.known && !obd_pid_supported(&bench.client.pids, 0x1C));
}

// Vehículo J1979-2: no responde al servicio 01 y se lee todo por UDS, con el mismo ciclo.
static void check_j1979_2(void)
{
    bench_start(&bench);
    bench.fake.j1979_2 = true;
    run_for(&bench.client, &bench.clock, 10000);
    assert(bench.client.uses_uds && bench.client.pids.complete);
    assert(bench.fake.pid_requests[0x00] == 1); // se probó una vez
    assert(bench.fake.pid_requests[0x0C] == 0);
    assert(bench.cap.emitted >= 9);
    assert(strstr(bench.cap.last_json, "\"rpm\":800.00") &&
           strstr(bench.cap.last_json, "\"coolant_c\":90") &&
           strstr(bench.cap.last_json, "\"dtcs\":[\"P0118\"]"));
    assert(logged(&bench.cap, "SAE J1979-2"));
    assert(logged(&bench.cap, "DTC pendientes (07)   P0133"));
    assert(logged(&bench.cap, "DTC permanentes (0A)  ninguno"));
    assert(logged(&bench.cap, "VIN:       no disponible"));
}

// Al reconectar se vuelve a probar el servicio 01: puede ser otro vehículo.
static void check_source_follows_vehicle(void)
{
    bench_start(&bench);
    bench.fake.j1979_2 = true;
    run_for(&bench.client, &bench.clock, 3000);
    assert(bench.client.uses_uds);
    bench.fake.bus_error = true;
    while (bench.elm.session.connected) {
        bench.clock.now += obd_client_step(&bench.client, NULL);
    }
    bench.fake.bus_error = false;
    bench.fake.j1979_2 = false;
    run_for(&bench.client, &bench.clock, 5000);
    assert(!bench.client.uses_uds && bench.client.pids.known);
    assert(bench.fake.pid_requests[0x0C] > 0);
}

// La ECU pide tiempo (7F 22 78) y tarda más que el plazo normal: se espera, con un límite.
static void check_response_pending(void)
{
    bench_start(&bench);
    bench.fake.j1979_2 = true;
    run_for(&bench.client, &bench.clock, 3000);
    uint8_t response[8];
    size_t length = 0;
    bench.stream.pending_ms = 4500;
    bench.fake.uds_pending = 2;
    const unsigned requests = bench.fake.bus_requests;
    const uint32_t before = bench.clock.now;
    assert(obd_request_pid(&bench.client.uds_transport, 0x0C, response, sizeof response,
                           &length) == OBD_OK);
    assert(length == 4 && bench.clock.now - before > 9000);
    assert(bench.fake.bus_requests == requests + 1); // no se repite la solicitud

    bench.fake.uds_pending = 20;
    const uint32_t start = bench.clock.now;
    assert(obd_request_pid(&bench.client.uds_transport, 0x0C, response, sizeof response,
                           &length) == OBD_ERR_NO_RESPONSE);
    assert(bench.clock.now - start <= 5000 + 4 * 5500);
}

// Ctrl+C a mitad del descubrimiento: no es un fallo del vehículo.
static void check_cancelled_discovery(void)
{
    bench_start(&bench);
    stop_requested = true; // corta la espera entre 01 00 y 01 20
    obd_client_step(&bench.client, NULL);
    stop_requested = false;
    assert(bench.fake.bus_requests == 1);
    assert(bench.elm.session.connected);
    assert(bench.client.power.silent_count == 0);
    assert(bench.cap.emitted == 0);
}

// Ctrl+C mientras se lee un PID lento: igual que en cualquier otra solicitud.
static void check_cancelled_slow_pid(void)
{
    bench_start(&bench);
    run_for(&bench.client, &bench.clock, 3500);
    unsigned emitted = bench.cap.emitted;
    unsigned logs = bench.cap.log_count;
    unsigned reads = bench.fake.voltage_reads;
    unsigned rpm = bench.fake.pid_requests[0x0C];
    stop_at_speed = bench.fake.pid_requests[0x0D] + 1;
    stop_fake = &bench.fake;
    obd_client_step(&bench.client, NULL);
    stop_fake = NULL;
    assert(bench.fake.pid_requests[0x0C] == rpm + 1); // sí llegó a empezar la muestra
    assert(bench.cap.emitted == emitted && bench.cap.log_count == logs);
    assert(bench.fake.voltage_reads == reads);
    assert(bench.elm.session.connected && bench.client.power.silent_count == 0);
}

// El adaptador se desconecta y vuelve mientras se atiende cmd: hay que reiniciarlo, porque
// perdió los ajustes (sin ATH1 no se entendería ninguna respuesta más).
static void check_lost_during(const char *cmd)
{
    bench_start(&bench);
    run_for(&bench.client, &bench.clock, 5000);
    assert(bench.fake.resets == 1 && bench.cap.emitted > 0);
    bench.fake.fail_cmd = cmd;
    bench.fake.fail_times = 1;
    run_for(&bench.client, &bench.clock, 90000);
    assert(bench.fake.fail_times == 0);
    assert(bench.fake.resets == 2);
    unsigned emitted = bench.cap.emitted;
    run_for(&bench.client, &bench.clock, 10000);
    assert(bench.elm.session.connected && bench.cap.emitted >= emitted + 9);
}

// Se pierde la conexión entre las máscaras: al volver, se leen todas.
static void check_lost_during_masks(bool bus_error)
{
    bench_start(&bench);
    bench.fake.fail_cmd = "0120";
    bench.fake.fail_times = 1;
    bench.fake.fail_with_bus_error = bus_error;
    run_for(&bench.client, &bench.clock, 15000);
    assert(bench.fake.resets == 2);
    assert(bench.client.pids.complete && bench.cap.emitted >= 9);
}

// Si 01 20 falla siempre, se sigue con la lista incompleta en lugar de reconectar sin fin.
static void check_masks_always_fail(void)
{
    bench_start(&bench);
    bench.fake.fail_cmd = "0120";
    bench.fake.fail_times = 1000;
    bench.fake.fail_with_bus_error = true;
    run_for(&bench.client, &bench.clock, 15000);
    assert(bench.fake.resets == 2);
    assert(bench.client.pids.known && !bench.client.pids.complete);
    assert(bench.cap.emitted >= 9);
}

// Un adaptador con un nombre que trae control o saltos de línea no parte el registro.
static void check_hostile_adapter_name(void)
{
    vclock_t clock = {5000};
    elm327_fake_t fake;
    elm327_fake_init(&fake);
    fake.name = "EVIL\x1b[2J\tX\xc2\x9b" "2J";
    fake_stream_t s;
    elm327_stream_t stream;
    stream_setup(&s, &stream, &clock, &fake);
    capture_t cap;
    memset(&cap, 0, sizeof cap);
    static obd_client_t client;
    elm327_adapter_t elm;
    const obd_client_config_t config = {1000, 60000, false};
    const obd_clock_t vclock = {vclock_now, vclock_sleep, &clock};
    const obd_client_io_t io = {cap_log, cap_emit, NULL, &cap};
    const vehicle_adapter_t adapter = elm327_adapter_init(&elm, elm327_stream_exchange, &stream);
    assert(obd_client_init(&client, &config, adapter, vclock, io, NULL));
    obd_client_step(&client, NULL);
    assert(logged(&cap, "Adaptador: EVIL?[2J?X??2J"));
    for (unsigned i = 0; i < cap.log_count && i < 64; ++i) {
        for (const char *c = cap.logs[i]; *c; ++c) {
            assert((unsigned char)*c >= 0x20 && (unsigned char)*c != 0x7F);
        }
    }
}

int main(void)
{
    check_stream();
    check_client();
    check_learned_protocol();
    check_cancelled_slow_pid();
    check_lost_during("0106"); // PID lento
    check_lost_during("ATRV");
    check_lost_during("03");
    check_lost_during_masks(false);
    check_lost_during_masks(true);
    check_masks_always_fail();
    check_link_outage();
    check_outage_after_bus_error();
    check_probe_keeps_suspended();
    check_cancelled_sample();
    check_hostile_adapter_name();
    check_unsupported_pid();
    check_unknown_pids();
    check_gnss(false);
    check_gnss(true);
    check_discover_after_silence();
    check_bus_error_on_discovery();
    check_rediscover_on_reconnect();
    check_cancelled_discovery();
    check_j1979_2();
    check_source_follows_vehicle();
    check_response_pending();
    puts("obd_client_test: OK");
    return 0;
}
