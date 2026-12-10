// Arnés de demostración para Wokwi (ESP32): corre el mismo `obd_client` del firmware de
// producto sobre un `vehicle_adapter_t` simulado controlado por el interruptor de motor.
// El firmware de producto vive en firmware/main/ (ESP-IDF); este sketch no recibe lógica
// de aplicación propia.

#include <Arduino.h>

#include "hal_audio.h"
#include "hal_oled.h"
#include "hal_sd.h"

extern "C" {
#include "alerts.h"
#include "obd_client.h"
#include "vehicle_adapter.h"
}

static constexpr const char *FIRMWARE_VERSION = "wokwi";
static constexpr int GNSS_RX_PIN = 16;
static constexpr int GNSS_TX_PIN = 17;
// Interruptor "motor": arriba (HIGH) en marcha, abajo (LOW) llave quitada.
static constexpr int ENGINE_SWITCH_PIN = 27;
static constexpr double SIM_ACTIVE_VOLTAGE = 13.9;
static constexpr double SIM_REST_VOLTAGE = 12.4;
static constexpr uint32_t SAMPLE_INTERVAL_MS = 1000;
// DTC cada 5 s para que el ciclo simulado de 20 pasos muestre 0, 1 y 3 DTC.
static constexpr uint32_t SIM_DTC_INTERVAL_MS = 5000;

struct SimAdapter {
    bool connected;
    unsigned step;
};

static SimAdapter sim_ctx = {false, 0};
static obd_client_t client;
static bool ready = false;
static hal_oled::Status status{};

static bool engine_is_on()
{
    return digitalRead(ENGINE_SWITCH_PIN) == HIGH;
}

static vehicle_connection_t sim_ensure(void *context, uint32_t, obd_protocol_t, uint32_t *)
{
    SimAdapter *sim = static_cast<SimAdapter *>(context);
    if (!sim->connected) {
        sim->connected = true;
        return VEHICLE_CONNECTED;
    }
    return VEHICLE_READY;
}

static void sim_suspend(void *context)
{
    static_cast<SimAdapter *>(context)->connected = false;
}

static size_t sim_request(void *context, uint8_t service, const uint8_t *data, size_t data_len,
                          uint8_t *response, size_t capacity)
{
    if (!engine_is_on()) {
        return 0;
    }
    SimAdapter *sim = static_cast<SimAdapter *>(context);
    // Máscara 01 00: anuncia soporte de los 3 PID simulados (05, 0C, 0D).
    if (service == 0x01 && data_len == 1 && data && data[0] == 0x00) {
        if (capacity < 6) {
            return 0;
        }
        response[0] = 0x41;
        response[1] = 0x00;
        response[2] = 0x08; // PID 05
        response[3] = 0x18; // PID 0C y 0D
        response[4] = 0x00;
        response[5] = 0x00;
        return 6;
    }
    return obd_simulated_request(&sim->step, service, data, data_len, response, capacity);
}

static bool sim_read_voltage(void *, double *volts)
{
    if (!volts) {
        return false;
    }
    *volts = engine_is_on() ? SIM_ACTIVE_VOLTAGE : SIM_REST_VOLTAGE;
    return true;
}

static bool sim_name(void *, char *buffer, size_t capacity)
{
    return snprintf(buffer, capacity, "Wokwi OBD Sim") > 0;
}

static uint32_t now_ms(void *)
{
    return millis();
}

static void check_mute_switch()
{
    bool muted_now = hal_audio::is_muted();
    if (muted_now != status.audio_muted) {
        status.audio_muted = muted_now;
        if (muted_now) {
            hal_audio::stop();
        }
        hal_oled::render(FIRMWARE_VERSION, status);
    }
}

static bool sleep_ms(void *, uint32_t ms)
{
    uint32_t start = millis();
    do {
        check_mute_switch();
        delay(ms > 10 ? 10 : ms);
    } while ((uint32_t)(millis() - start) < ms);
    return true;
}

static void log_line(void *, const char *text)
{
    Serial.println(text);
}

static void emit_line(void *, const char *json)
{
    Serial.println(json);
    hal_sd::append_sample(json);
}

void setup()
{
    Serial.begin(115200);
    Serial2.begin(9600, SERIAL_8N1, GNSS_RX_PIN, GNSS_TX_PIN);
    hal_audio::begin();
    pinMode(ENGINE_SWITCH_PIN, INPUT_PULLUP);
    status.audio_muted = hal_audio::is_muted();
    status.protocol_label = "SIM";

    hal_oled::begin(FIRMWARE_VERSION);
    status.sd_ready = hal_sd::begin();

    vehicle_adapter_t adapter = {};
    adapter.context = &sim_ctx;
    adapter.transport.request = sim_request;
    adapter.transport.context = &sim_ctx;
    adapter.ensure = sim_ensure;
    adapter.suspend = sim_suspend;
    adapter.read_voltage = sim_read_voltage;
    adapter.name = sim_name;

    const obd_client_config_t config = {SAMPLE_INTERVAL_MS, SIM_DTC_INTERVAL_MS, false};
    const obd_clock_t clock = {now_ms, sleep_ms, nullptr};
    const obd_client_io_t io = {log_line, emit_line, nullptr, nullptr};
    ready = obd_client_init(&client, &config, adapter, clock, io, nullptr);

    if (!status.audio_muted) {
        hal_audio::play_startup();
    }
    hal_oled::render(FIRMWARE_VERSION, status);
}

void loop()
{
    if (!ready) {
        sleep_ms(nullptr, 1000);
        return;
    }

    check_mute_switch();
    bool emitted = false;
    uint32_t wait = obd_client_step(&client, &emitted);

    status.sleeping = client.power.state == POWER_SLEEP;
    status.engine_off_suspected = client.power.state == POWER_SUSPECT_OFF;

    if (emitted) {
        ++sim_ctx.step;
        unsigned sync_phase = sim_ctx.step % 15;
        using hal_oled::MobileState;
        if (sync_phase < 5) {
            status.mobile_state = MobileState::Offline;
        } else if (sync_phase < 10) {
            status.mobile_state = MobileState::Connecting;
        } else {
            status.mobile_state = MobileState::ConnectedSyncing;
        }

        const telemetry_sample_t &sample = client.last_sample;
        status.obd_reading = true;
        status.obd_pulse = !status.obd_pulse;
        status.gnss_has_fix = false;

        static const alerts_config_t demo_alerts = ALERTS_CONFIG_DEMO;
        status.alert = alerts_evaluate(&demo_alerts, sample.rpm, sample.coolant_c,
                                       client.dtc.stored.count > 0 ? client.dtc.stored.codes[0]
                                                                   : nullptr);
        hal_audio::update_alert(status.alert.active, status.audio_muted);
    } else if (!client.connected || client.power.state != POWER_ACTIVE) {
        status.mobile_state = hal_oled::MobileState::Offline;
        status.obd_reading = false;
        status.gnss_has_fix = false;
        status.alert = alert_t{};
        hal_audio::stop();
    }

    hal_oled::render(FIRMWARE_VERSION, status);
    sleep_ms(nullptr, wait);
}
