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
#include "simulated_vehicle.h"
}

static constexpr const char *FIRMWARE_VERSION = "wokwi";
// Interruptor "motor": arriba (HIGH) en marcha, abajo (LOW) llave quitada.
static constexpr int ENGINE_SWITCH_PIN = 27;
static constexpr uint32_t SAMPLE_INTERVAL_MS = 1000;
// DTC cada 5 s para que el ciclo simulado de 20 pasos muestre 0, 1 y 3 DTC.
static constexpr uint32_t SIM_DTC_INTERVAL_MS = 5000;

static simulated_vehicle_t vehicle{};
static obd_client_t client;
static bool ready = false;
static hal_oled::Status status{};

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
    hal_audio::begin();
    pinMode(ENGINE_SWITCH_PIN, INPUT_PULLUP);
    status.audio_muted = hal_audio::is_muted();
    status.protocol_label = "SIM";

    hal_oled::begin(FIRMWARE_VERSION);
    status.sd_ready = hal_sd::begin();

    const vehicle_adapter_t adapter = simulated_vehicle_adapter(&vehicle);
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
    vehicle.engine_on = digitalRead(ENGINE_SWITCH_PIN) == HIGH;
    vehicle.step = client.sequence;
    bool emitted = false;
    uint32_t wait = obd_client_step(&client, &emitted);

    status.sleeping = client.power.state == POWER_SLEEP;
    status.engine_off_suspected = client.power.state == POWER_SUSPECT_OFF;

    if (emitted) {
        unsigned sync_phase = client.last_sample.sequence % 15;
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
        status.gnss_has_fix = client.last_fix.valid;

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
