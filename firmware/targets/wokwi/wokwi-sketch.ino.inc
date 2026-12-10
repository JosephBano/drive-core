#include <Arduino.h>

#include "hal_audio.h"
#include "hal_oled.h"
#include "hal_sd.h"

extern "C" {
#include "dtc_monitor.h"
#include "gnss.h"
#include "power_monitor.h"
#include "telemetry.h"
}

static constexpr const char *FIRMWARE_VERSION = "v1.0";
static constexpr int GNSS_RX_PIN = 16;
static constexpr int GNSS_TX_PIN = 17;
// Interruptor "motor": arriba (HIGH) en marcha, abajo (LOW) llave quitada.
static constexpr int ENGINE_SWITCH_PIN = 27;
// Llave quitada: la ECU no responde y la batería queda en reposo.
static constexpr double SIM_REST_VOLTAGE = 12.4;
static constexpr unsigned long SAMPLE_INTERVAL_MS = 1000;
// DTC cada 5 s para que el ciclo simulado de 20 pasos muestre 0, 1 y 3 DTC.
static constexpr uint32_t SIM_DTC_INTERVAL_MS = 5000;

static hal_oled::Status status{};
static unsigned step_counter = 0;
static unsigned long last_sample_ms = 0;
static dtc_monitor_t dtc_state;
static power_monitor_t power;
static char sample_line[512];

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

void setup()
{
    Serial.begin(115200);
    Serial2.begin(9600, SERIAL_8N1, GNSS_RX_PIN, GNSS_TX_PIN);
    hal_audio::begin();
    pinMode(ENGINE_SWITCH_PIN, INPUT_PULLUP);
    const power_config_t power_config = POWER_CONFIG_DEFAULT;
    power_monitor_init(&power, &power_config);
    status.audio_muted = hal_audio::is_muted();
    status.obd_pulse = true;
    status.protocol_label = "SIM"; // transporte simulado, sin adaptador
    dtc_monitor_init(&dtc_state, SIM_DTC_INTERVAL_MS, SIM_DTC_INTERVAL_MS);

    hal_oled::begin(FIRMWARE_VERSION);
    status.sd_ready = hal_sd::begin();
    if (!status.audio_muted) {
        hal_audio::play_startup();
    }
    last_sample_ms = millis() - SAMPLE_INTERVAL_MS;
}

void loop()
{
    check_mute_switch();

    unsigned long now = millis();
    if ((now - last_sample_ms) < SAMPLE_INTERVAL_MS) {
        delay(10);
        return;
    }
    last_sample_ms = now;

    // Reposo con motor apagado: en REPOSO no hay muestras OBD, solo ATRV espaciado.
    const bool engine_on = digitalRead(ENGINE_SWITCH_PIN) == HIGH;
    const power_action_t action = power_monitor_next(&power, (uint32_t)now);
    if (action != POWER_ACTION_SAMPLE) {
        power_input_t probe = {};
        if (action == POWER_ACTION_PROBE_VOLTAGE) {
            probe.voltage_tried = true;
            probe.has_voltage = true;
            probe.voltage_v = engine_on ? 13.9 : SIM_REST_VOLTAGE;
        } else if (action == POWER_ACTION_PROBE_OBD) {
            probe.obd_tried = true;
            probe.obd_ok = engine_on;
            probe.rpm = engine_on ? 800.0 : 0.0;
        }
        power_monitor_update(&power, action == POWER_ACTION_WAIT ? nullptr : &probe,
                             (uint32_t)now);
        status.sleeping = power.state == POWER_SLEEP;
        status.engine_off_suspected = power.state == POWER_SUSPECT_OFF;
        status.obd_reading = false;
        status.gnss_has_fix = false;
        // Sin lecturas no hay alerta vigente: la OLED no debe seguir mostrándola.
        status.alert = alert_t{};
        hal_audio::stop();
        hal_oled::render(FIRMWARE_VERSION, status);
        return;
    }
    if (!engine_on) {
        // Llave quitada: la solicitud no tiene respuesta.
        power_input_t silent = {};
        silent.obd_tried = true;
        silent.voltage_tried = true;
        silent.has_voltage = true;
        silent.voltage_v = SIM_REST_VOLTAGE;
        power_monitor_update(&power, &silent, (uint32_t)now);
        status.sleeping = power.state == POWER_SLEEP;
        status.engine_off_suspected = power.state == POWER_SUSPECT_OFF;
        status.obd_reading = false;
        status.gnss_has_fix = false;
        // Sin lecturas no hay alerta vigente: la OLED no debe seguir mostrándola.
        status.alert = alert_t{};
        hal_audio::stop();
        hal_oled::render(FIRMWARE_VERSION, status);
        return;
    }

    const unsigned step = step_counter++;
    telemetry_sample_t sample;
    gnss_fix_t fix = {false, 0.0, 0.0, 0.0};

    // Simula el ciclo de conexión móvil para visualizar estados en pantalla.
    unsigned sync_phase = step % 15;
    using hal_oled::MobileState;
    if (sync_phase < 5) {
        status.mobile_state = MobileState::Offline;
    } else if (sync_phase < 10) {
        status.mobile_state = MobileState::Connecting;
    } else {
        status.mobile_state = MobileState::ConnectedSyncing;
    }

    status.obd_pulse = step_counter % 2 == 0;
    // telemetry-v2 con el mismo productor que simulate y el firmware ESP-IDF.
    status.obd_reading = telemetry_simulate_v2(step, (uint32_t)now, &dtc_state, &sample, &fix,
                                               sample_line, sizeof sample_line);
    status.gnss_has_fix = status.obd_reading && fix.valid;
    power_input_t reading = {};
    reading.obd_tried = true;
    reading.obd_ok = status.obd_reading;
    reading.rpm = sample.rpm;
    reading.voltage_tried = true;
    reading.has_voltage = status.obd_reading && sample.has_battery_v;
    reading.voltage_v = sample.battery_v;
    power_monitor_update(&power, &reading, (uint32_t)now);
    status.sleeping = power.state == POWER_SLEEP;
    status.engine_off_suspected = power.state == POWER_SUSPECT_OFF;
    if (status.obd_reading) {
        printf("%s\n", sample_line);
        fflush(stdout);
        hal_sd::append_sample(sample_line);

        static const alerts_config_t demo_alerts = ALERTS_CONFIG_DEMO;
        status.alert = alerts_evaluate(&demo_alerts, sample.rpm, sample.coolant_c,
                                       dtc_state.stored.count > 0 ? dtc_state.stored.codes[0]
                                                                  : nullptr);
        hal_audio::update_alert(status.alert.active, status.audio_muted);
    }

    hal_oled::render(FIRMWARE_VERSION, status);
}
