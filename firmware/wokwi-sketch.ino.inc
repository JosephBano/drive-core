#include <Arduino.h>

#include "hal_audio.h"
#include "hal_oled.h"
#include "hal_sd.h"

extern "C" {
#include "gnss.h"
#include "obd.h"
#include "telemetry.h"
}

static constexpr const char *FIRMWARE_VERSION = "v1.0";
static constexpr int GNSS_RX_PIN = 16;
static constexpr int GNSS_TX_PIN = 17;
static constexpr unsigned long SAMPLE_INTERVAL_MS = 1000;

static hal_oled::Status status{};
static unsigned step_counter = 0;
static unsigned long last_sample_ms = 0;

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
    char nmea[128];

    status.gnss_has_fix = gnss_simulate_rmc(step, nmea, sizeof nmea) > 0 &&
                          gnss_parse_rmc(nmea, &fix) && fix.valid;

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
    status.obd_reading = telemetry_collect_simulated(step, &sample);
    if (status.obd_reading) {
        char line[160];
        int written = telemetry_format_json(&sample, line, sizeof line);
        if (written > 0 && (size_t)written < sizeof line) {
            printf("%s\n", line);
            fflush(stdout);
            hal_sd::append_sample(line);
        }

        uint8_t dtc_raw[8];
        char dtcs[2][6];
        size_t dtc_len = obd_simulate_dtcs(step, dtc_raw, sizeof dtc_raw);
        int dtc_count = obd_decode_dtcs(dtc_raw, dtc_len, dtcs, 2);
        status.alert = alerts_evaluate(sample.rpm, sample.coolant_c,
                                       dtc_count > 0 ? dtcs[0] : nullptr);
        hal_audio::update_alert(status.alert.active, status.audio_muted);
    }

    hal_oled::render(FIRMWARE_VERSION, status);
}
