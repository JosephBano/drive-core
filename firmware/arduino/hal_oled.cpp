#include "hal_oled.h"

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

namespace hal_oled {
static constexpr int OLED_WIDTH = 128;
static constexpr int OLED_HEIGHT = 64;
static constexpr uint8_t OLED_ADDR = 0x3C;
#if defined(ESP8266)
// Placa de pruebas (puente de banco): D2 / D1 de la NodeMCU.
static constexpr int OLED_SDA_PIN = 4;
static constexpr int OLED_SCL_PIN = 5;
#else
static constexpr int OLED_SDA_PIN = 21;
static constexpr int OLED_SCL_PIN = 22;
#endif

static Adafruit_SSD1306 display(OLED_WIDTH, OLED_HEIGHT, &Wire, -1);
static bool oled_ready = false;

void begin(const char *firmware_version)
{
    Wire.begin(OLED_SDA_PIN, OLED_SCL_PIN);
    oled_ready = display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR);
    if (oled_ready) {
        display.clearDisplay();
        display.setTextSize(1);
        display.setTextColor(SSD1306_WHITE);
        display.setCursor(0, 18);
        display.printf("DriveCore %s", firmware_version);
        display.setCursor(0, 32);
        display.println("Iniciando sistema...");
        display.display();
    }
}

static const char *mobile_status_label(MobileState state)
{
    switch (state) {
    case MobileState::Connecting:
        return "CONECTANDO";
    case MobileState::ConnectedSyncing:
        return "CONECTADO";
    default:
        return "DESCONECT.";
    }
}

static const char *sync_status_label(MobileState state)
{
    return state == MobileState::ConnectedSyncing ? "ACTIVA" : "EN ESPERA";
}

void render(const char *firmware_version, const Status &status)
{
    if (!oled_ready) {
        return;
    }

    display.clearDisplay();
    display.setTextSize(1);
    display.setTextColor(SSD1306_WHITE);

    // Cabecera: versión del firmware y estado de almacenamiento local
    display.setCursor(0, 0);
    display.printf("DriveCore %s", firmware_version);
    display.setCursor(92, 0);
    display.print(status.sd_ready ? "SD:OK" : "SD:--");
    display.drawLine(0, 10, OLED_WIDTH - 1, 10, SSD1306_WHITE);

    // Estado de adquisición OBD-II y GNSS
    display.setCursor(0, 13);
    char pulse = (status.obd_pulse) ? '*' : ' ';
    // Durante la conexión se ve el protocolo detectado (o "?" mientras se busca).
    if (status.sleeping) {
        // Reposo: no se consulta el vehículo; solo se vigila el voltaje (ATRV).
        display.print("OBD : REPOSO   ATRV");
    } else if (status.engine_off_suspected) {
        display.printf("OBD : APAGADO? %c %.5s", pulse,
                       status.protocol_label ? status.protocol_label : "?");
    } else {
        display.printf("OBD : %s %c %.5s", status.obd_reading ? "LEYENDO" : "ESPERA ", pulse,
                       status.protocol_label ? status.protocol_label : "?");
    }

    // Estado de conexión móvil y sincronización
    display.setCursor(0, 23);
    display.printf("APP : %s", mobile_status_label(status.mobile_state));

    display.setCursor(0, 33);
    display.printf("SYNC: %-9s %s", sync_status_label(status.mobile_state),
                   status.gnss_has_fix ? "GPS" : "---");

    display.drawLine(0, 43, OLED_WIDTH - 1, 43, SSD1306_WHITE);

    // Sección de advertencia urgente con estado del switch de audio
    if (status.alert.active) {
        if (!status.audio_muted) {
            display.fillRect(0, 45, OLED_WIDTH, 19, SSD1306_WHITE);
            display.setTextColor(SSD1306_BLACK);
            display.setCursor(2, 46);
            display.print("! REVISAR URGENTE !");
            display.setCursor(2, 55);
            display.printf("%-11s SND:ON", status.alert.reason);
        } else {
            display.setCursor(0, 46);
            display.print("! REVISAR URGENTE !");
            display.setCursor(0, 56);
            display.printf("%-11s MUTE", status.alert.reason);
        }
    } else {
        display.setCursor(0, 49);
        display.print(status.audio_muted ? "AVISO: OK   [MUTE]" : "AVISO: SIN ALERTAS");
    }

    display.display();
}
}
