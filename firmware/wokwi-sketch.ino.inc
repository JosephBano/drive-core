#include <Arduino.h>
#include <Wire.h>
#include <SPI.h>
#include <SD.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

extern "C" {
#include "gnss.h"
#include "obd.h"
#include "telemetry.h"
}

static constexpr const char *FIRMWARE_VERSION = "v1.0";

static constexpr int OLED_WIDTH = 128;
static constexpr int OLED_HEIGHT = 64;
static constexpr uint8_t OLED_ADDR = 0x3C;
static constexpr int OLED_SDA_PIN = 21;
static constexpr int OLED_SCL_PIN = 22;

static constexpr int SD_CS_PIN = 5;
static constexpr int BUZZER_PIN = 25;
static constexpr int MUTE_SWITCH_PIN = 26;
static constexpr int GNSS_RX_PIN = 16;
static constexpr int GNSS_TX_PIN = 17;

static constexpr unsigned long SAMPLE_INTERVAL_MS = 1000;

static constexpr double ALERT_RPM_THRESHOLD = 2600.0;
static constexpr double ALERT_COOLANT_THRESHOLD = 85.0;

enum MobileState {
    MOBILE_OFFLINE = 0,
    MOBILE_CONNECTING,
    MOBILE_CONNECTED_SYNCING
};

static Adafruit_SSD1306 display(OLED_WIDTH, OLED_HEIGHT, &Wire, -1);
static bool oled_ready = false;
static bool sd_ready = false;
static bool obd_reading = false;
static bool gnss_has_fix = false;
static bool warning_active = false;
static bool audio_muted = false;
static char warning_reason[16] = "";
static MobileState mobile_state = MOBILE_OFFLINE;

static unsigned step_counter = 0;
static unsigned long last_sample_ms = 0;

static bool log_sample_to_sd(const char *json_line)
{
    if (!sd_ready) {
        return false;
    }

    File file = SD.open("/telemetry.jsonl", FILE_APPEND);
    if (!file) {
        return false;
    }

    bool ok = file.println(json_line) > 0;
    file.flush();
    file.close();
    return ok;
}

static const char *mobile_status_label(int state)
{
    switch (state) {
    case MOBILE_CONNECTING:
        return "CONECTANDO";
    case MOBILE_CONNECTED_SYNCING:
        return "CONECTADO";
    default:
        return "DESCONECT.";
    }
}

static const char *sync_status_label(int state)
{
    return state == MOBILE_CONNECTED_SYNCING ? "ACTIVA" : "EN ESPERA";
}

static void render_oled()
{
    if (!oled_ready) {
        return;
    }

    display.clearDisplay();
    display.setTextSize(1);
    display.setTextColor(SSD1306_WHITE);

    // Cabecera: versión del firmware y estado de almacenamiento local
    display.setCursor(0, 0);
    display.printf("DriveCore %s", FIRMWARE_VERSION);
    display.setCursor(92, 0);
    display.print(sd_ready ? "SD:OK" : "SD:--");
    display.drawLine(0, 10, OLED_WIDTH - 1, 10, SSD1306_WHITE);

    // Estado de adquisición OBD-II y GNSS
    display.setCursor(0, 13);
    char pulse = (step_counter % 2 == 0) ? '*' : ' ';
    display.printf("OBD : %s %c", obd_reading ? "LEYENDO" : "ESPERA ", pulse);

    // Estado de conexión móvil y sincronización
    display.setCursor(0, 23);
    display.printf("APP : %s", mobile_status_label(mobile_state));

    display.setCursor(0, 33);
    display.printf("SYNC: %-9s %s", sync_status_label(mobile_state),
                   gnss_has_fix ? "GPS" : "---");

    display.drawLine(0, 43, OLED_WIDTH - 1, 43, SSD1306_WHITE);

    // Sección de advertencia urgente con estado del switch de audio
    if (warning_active) {
        if (!audio_muted) {
            display.fillRect(0, 45, OLED_WIDTH, 19, SSD1306_WHITE);
            display.setTextColor(SSD1306_BLACK);
            display.setCursor(2, 46);
            display.print("! REVISAR URGENTE !");
            display.setCursor(2, 55);
            display.printf("%-11s SND:ON", warning_reason);
        } else {
            display.setCursor(0, 46);
            display.print("! REVISAR URGENTE !");
            display.setCursor(0, 56);
            display.printf("%-11s MUTE", warning_reason);
        }
    } else {
        display.setCursor(0, 49);
        display.print(audio_muted ? "AVISO: OK   [MUTE]" : "AVISO: SIN ALERTAS");
    }

    display.display();
}

static void check_mute_switch()
{
    // Switch a la derecha (GND / LOW) = audio apagado definitivo
    bool muted_now = (digitalRead(MUTE_SWITCH_PIN) == LOW);
    if (muted_now != audio_muted) {
        audio_muted = muted_now;
        if (audio_muted) {
            noTone(BUZZER_PIN);
        }
        render_oled();
    }
}

void setup()
{
    Serial.begin(115200);
    Serial2.begin(9600, SERIAL_8N1, GNSS_RX_PIN, GNSS_TX_PIN);
    pinMode(BUZZER_PIN, OUTPUT);
    pinMode(MUTE_SWITCH_PIN, INPUT_PULLUP);
    audio_muted = (digitalRead(MUTE_SWITCH_PIN) == LOW);

    Wire.begin(OLED_SDA_PIN, OLED_SCL_PIN);
    oled_ready = display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR);
    if (oled_ready) {
        display.clearDisplay();
        display.setTextSize(1);
        display.setTextColor(SSD1306_WHITE);
        display.setCursor(0, 18);
        display.printf("DriveCore %s", FIRMWARE_VERSION);
        display.setCursor(0, 32);
        display.println("Iniciando sistema...");
        display.display();
    }

    sd_ready = SD.begin(SD_CS_PIN);
    if (!audio_muted) {
        tone(BUZZER_PIN, 2000, 80);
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

    telemetry_sample_t sample;
    gnss_fix_t fix = {false, 0.0, 0.0, 0.0};
    char line[160];
    char nmea[128];

    if (gnss_simulate_rmc(step_counter, nmea, sizeof nmea) > 0 &&
        gnss_parse_rmc(nmea, &fix)) {
        gnss_has_fix = fix.valid;
    } else {
        gnss_has_fix = false;
    }

    // Simula el ciclo de conexión móvil para visualizar estados en pantalla
    unsigned sync_phase = step_counter % 15;
    if (sync_phase < 5) {
        mobile_state = MOBILE_OFFLINE;
    } else if (sync_phase < 10) {
        mobile_state = MOBILE_CONNECTING;
    } else {
        mobile_state = MOBILE_CONNECTED_SYNCING;
    }

    obd_reading = telemetry_collect_simulated(step_counter++, &sample);
    if (obd_reading) {
        int written = telemetry_format_json(&sample, line, sizeof line);
        if (written > 0 && (size_t)written < sizeof line) {
            printf("%s\n", line);
            fflush(stdout);
            log_sample_to_sd(line);
        }

        uint8_t dtc_raw[8];
        char dtcs[2][6];
        size_t dtc_len = obd_simulate_dtcs(step_counter - 1, dtc_raw, sizeof dtc_raw);
        int dtc_count = obd_decode_dtcs(dtc_raw, dtc_len, dtcs, 2);

        bool has_dtc = dtc_count > 0;
        bool high_temp = sample.coolant_c >= ALERT_COOLANT_THRESHOLD;
        bool high_rpm = sample.rpm >= ALERT_RPM_THRESHOLD;
        bool has_warning = has_dtc || high_temp || high_rpm;

        if (has_warning) {
            warning_active = true;
            if (has_dtc) {
                snprintf(warning_reason, sizeof warning_reason, "DTC:%s", dtcs[0]);
            } else if (high_temp && high_rpm) {
                snprintf(warning_reason, sizeof warning_reason, "TEMP+RPM");
            } else if (high_temp) {
                snprintf(warning_reason, sizeof warning_reason, "TEMP ALTA");
            } else {
                snprintf(warning_reason, sizeof warning_reason, "RPM ALTA");
            }
            if (!audio_muted) {
                tone(BUZZER_PIN, 2500, 120);
            } else {
                noTone(BUZZER_PIN);
            }
        } else {
            warning_active = false;
            warning_reason[0] = '\0';
            noTone(BUZZER_PIN);
        }
    }

    render_oled();
}
