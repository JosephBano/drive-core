#include <Arduino.h>

#include "hal_audio.h"
#include "hal_oled.h"
#include "hal_sd.h"

extern "C" {
#include "dtc_monitor.h"
#include "gnss.h"
#include "telemetry.h"
}

static constexpr const char *FIRMWARE_VERSION = "v1.0";
static constexpr int GNSS_RX_PIN = 16;
static constexpr int GNSS_TX_PIN = 17;
static constexpr unsigned long SAMPLE_INTERVAL_MS = 1000;
// DTC cada 5 s para que el ciclo simulado de 20 pasos muestre 0, 1 y 3 DTC.
static constexpr uint32_t SIM_DTC_INTERVAL_MS = 5000;

static hal_oled::Status status{};
static unsigned step_counter = 0;
static unsigned long last_sample_ms = 0;
static dtc_monitor_t dtc_state;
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
    if (status.obd_reading) {
        printf("%s\n", sample_line);
        fflush(stdout);
        hal_sd::append_sample(sample_line);

        status.alert = alerts_evaluate(sample.rpm, sample.coolant_c,
                                       dtc_state.stored.count > 0 ? dtc_state.stored.codes[0]
                                                                  : nullptr);
        hal_audio::update_alert(status.alert.active, status.audio_muted);
    }

    hal_oled::render(FIRMWARE_VERSION, status);
}
