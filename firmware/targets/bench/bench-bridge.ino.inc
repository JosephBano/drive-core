// Puente de banco: el cliente OBD del firmware (obd_client) corre en la placa y llega al
// ELM327 a través de la PC, que reenvía los bytes por Bluetooth (tools/elm327_bridge.py).
// Sirve para probar en un microcontrolador real (ESP8266 o ESP32) antes de tener el
// cliente Bluetooth del ESP32. Protocolo por USB, una línea ASCII por mensaje:
//
//   placa → PC:  C            conectar con el adaptador (si no lo está)
//                W <hex>      bytes para el adaptador
//                L <texto>    registro
//                J <json>     línea telemetry-v2
//   PC → placa:  U            conectado
//                D            sin conexión o se cayó
//                R <hex>      bytes recibidos del adaptador
//
// Pantalla, buzzer y silencio: los mismos HAL que el firmware (pines del ESP8266 en
// hal_oled.cpp y hal_audio.cpp).

#include <Arduino.h>
#include <Wire.h>

#include "hal_audio.h"
#include "hal_oled.h"

extern "C" {
#include "alerts.h"
#include "elm327_adapter.h"
#include "elm327_stream.h"
#include "obd_client.h"
}

static constexpr unsigned long BRIDGE_BAUD = 115200;
static constexpr uint32_t CONNECT_TIMEOUT_MS = 20000;
static constexpr uint32_t SAMPLE_INTERVAL_MS = 1000;
static constexpr uint32_t DTC_INTERVAL_MS = 60000;
static constexpr const char *FIRMWARE_VERSION = "banco";

static bool link_up = false;
static bool connect_answered = false;
static uint8_t rx[512]; // bytes del adaptador aún no leídos
static size_t rx_head = 0;
static size_t rx_tail = 0;
static char line[1100];
static size_t line_length = 0;
static bool line_overflow = false;
static unsigned rx_dropped = 0;

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static void handle_line(const char *text)
{
    if (strcmp(text, "U") == 0) {
        link_up = true;
        connect_answered = true;
    } else if (strcmp(text, "D") == 0) {
        link_up = false;
        connect_answered = true;
        rx_head = rx_tail = 0;
    } else if (text[0] == 'R' && text[1] == ' ') {
        // Mueve lo pendiente al inicio: el búfer entero queda libre para lo nuevo.
        if (rx_head > 0) {
            memmove(rx, rx + rx_head, rx_tail - rx_head);
            rx_tail -= rx_head;
            rx_head = 0;
        }
        for (const char *p = text + 2; p[0] && p[1]; p += 2) {
            int hi = hex_value(p[0]);
            int lo = hex_value(p[1]);
            if (hi < 0 || lo < 0) {
                break;
            }
            if (rx_tail < sizeof rx) {
                rx[rx_tail++] = (uint8_t)(hi << 4 | lo);
            } else {
                ++rx_dropped;
            }
        }
    }
}

// Lee lo que haya llegado por USB y procesa las líneas completas.
static void pump()
{
    while (Serial.available() > 0) {
        int c = Serial.read();
        if (c == '\n') {
            line[line_length] = '\0';
            if (!line_overflow) {
                handle_line(line);
            }
            line_length = 0;
            line_overflow = false;
        } else if (c != '\r') {
            if (line_length + 1 < sizeof line) {
                line[line_length++] = (char)c;
            } else {
                line_overflow = true;
            }
        }
    }
}

// Espera atendiendo el USB (el puente puede avisar que el enlace se cayó).
static void wait_ms(uint32_t ms)
{
    uint32_t start = millis();
    do {
        pump();
        delay(ms > 5 ? 5 : ms);
    } while ((uint32_t)(millis() - start) < ms);
}

static bool stream_connect(void *)
{
    if (link_up) {
        return true;
    }
    connect_answered = false;
    Serial.print("C\n");
    uint32_t start = millis();
    while (!connect_answered && (uint32_t)(millis() - start) < CONNECT_TIMEOUT_MS) {
        pump();
        delay(5);
    }
    return link_up;
}

static bool stream_write(void *, const uint8_t *data, size_t length)
{
    if (!link_up) {
        return false;
    }
    static const char digits[] = "0123456789ABCDEF";
    Serial.print("W ");
    for (size_t i = 0; i < length; ++i) {
        Serial.write(digits[data[i] >> 4]);
        Serial.write(digits[data[i] & 0x0F]);
    }
    Serial.print('\n');
    return true;
}

static int stream_read(void *, uint32_t timeout_ms)
{
    uint32_t start = millis();
    for (;;) {
        pump();
        if (!link_up) {
            return ELM327_STREAM_LOST;
        }
        if (rx_head < rx_tail) {
            return rx[rx_head++];
        }
        if ((uint32_t)(millis() - start) >= timeout_ms) {
            return ELM327_STREAM_TIMEOUT;
        }
        delay(1);
    }
}

static uint32_t now_ms(void *)
{
    return millis();
}

static bool sleep_ms(void *, uint32_t ms)
{
    wait_ms(ms);
    return true;
}

static void log_line(void *, const char *text)
{
    Serial.print("L ");
    Serial.print(text);
    Serial.print('\n');
}

static void emit_line(void *, const char *json)
{
    Serial.print("J ");
    Serial.print(json);
    Serial.print('\n');
}

static elm327_stream_t stream = {stream_connect, stream_write, stream_read, now_ms, nullptr};
static obd_client_t client;
static elm327_adapter_t elm;
static bool ready = false;
static hal_oled::Status status{};

// Dispositivos en el bus I2C (la pantalla suele estar en 0x3C).
static void log_i2c_scan()
{
    char text[96] = "I2C:";
    size_t pos = strlen(text);
    unsigned found = 0;
    for (uint8_t address = 1; address < 127; ++address) {
        Wire.beginTransmission(address);
        if (Wire.endTransmission() == 0 && pos + 6 < sizeof text) {
            pos += (size_t)snprintf(text + pos, sizeof text - pos, " 0x%02X", address);
            ++found;
        }
    }
    log_line(nullptr, found > 0 ? text : "I2C: ningún dispositivo (¿pantalla sin conectar?)");
}

static void check_mute()
{
    bool muted = hal_audio::is_muted();
    if (muted != status.audio_muted) {
        status.audio_muted = muted;
        if (muted) {
            hal_audio::stop();
        }
        log_line(nullptr, muted ? "Buzzer: silencio" : "Buzzer: activo");
        hal_oled::render(FIRMWARE_VERSION, status);
    }
}

// Pantalla y alertas con el estado del cliente tras cada ciclo.
static void update_status(bool emitted)
{
    status.mobile_state = hal_oled::MobileState::Offline;
    status.protocol_label = client.identified && client.identity.protocol != OBD_PROTOCOL_UNKNOWN
                                ? obd_protocol_label(client.identity.protocol)
                                : nullptr;
    status.sleeping = client.power.state == POWER_SLEEP;
    status.engine_off_suspected = client.power.state == POWER_SUSPECT_OFF;
    if (emitted) {
        const telemetry_sample_t &sample = client.last_sample;
        status.obd_reading = true;
        status.obd_pulse = !status.obd_pulse;
        // Vehículo real: el umbral de demostración (85 °C) sonaría con el motor caliente.
        status.alert = alerts_evaluate(nullptr, sample.rpm, sample.coolant_c,
                                       client.dtc.stored.count > 0 ? client.dtc.stored.codes[0]
                                                                   : nullptr);
        hal_audio::update_alert(status.alert.active, status.audio_muted);
    } else if (!client.connected || client.power.state != POWER_ACTIVE) {
        // Sin lecturas no hay alerta vigente: la pantalla no debe seguir mostrándola.
        status.obd_reading = false;
        status.alert = alert_t{};
        hal_audio::stop();
    }
    hal_oled::render(FIRMWARE_VERSION, status);
}

void setup()
{
    Serial.setRxBufferSize(1024);
    Serial.begin(BRIDGE_BAUD);
    delay(200);
    Serial.print("\n");
    hal_audio::begin();
    hal_oled::begin(FIRMWARE_VERSION);
    status.audio_muted = hal_audio::is_muted();
    const obd_client_config_t config = {SAMPLE_INTERVAL_MS, DTC_INTERVAL_MS, false};
    const obd_clock_t clock = {now_ms, sleep_ms, nullptr};
    // Sin memoria persistente: el protocolo aprendido dura hasta el siguiente reinicio.
    const obd_client_io_t io = {log_line, emit_line, nullptr, nullptr};
    const vehicle_adapter_t adapter = elm327_adapter_init(&elm, elm327_stream_exchange, &stream);
    ready = obd_client_init(&client, &config, adapter, clock, io, nullptr);
    log_line(nullptr, ready ? "DriveCore: puente de banco listo" : "DriveCore: error al iniciar");
#if defined(ESP8266) || defined(ESP32)
    char heap[48];
    snprintf(heap, sizeof heap, "Memoria libre: %u bytes", (unsigned)ESP.getFreeHeap());
    log_line(nullptr, heap);
#endif
    log_i2c_scan();
    char knob[64];
    snprintf(knob, sizeof knob, "Potenciómetro A0: %d de 1023 (%s)", analogRead(A0),
             status.audio_muted ? "silencio" : "buzzer activo");
    log_line(nullptr, knob);
    if (!status.audio_muted) {
        hal_audio::play_startup();
    }
    hal_oled::render(FIRMWARE_VERSION, status);
}

void loop()
{
    if (!ready) {
        wait_ms(1000);
        return;
    }
    check_mute();
    bool emitted = false;
    uint32_t wait = obd_client_step(&client, &emitted);
    update_status(emitted);
    if (rx_dropped > 0) {
        char text[64];
        snprintf(text, sizeof text, "Aviso: %u bytes del adaptador descartados", rx_dropped);
        log_line(nullptr, text);
        rx_dropped = 0;
    }
    wait_ms(wait);
}
