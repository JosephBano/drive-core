#include "hal_audio.h"

#include <Arduino.h>

namespace hal_audio {
#if defined(ESP8266)
// Placa de pruebas (puente de banco): buzzer en D5 y, en lugar del interruptor, un
// potenciómetro en A0 (0..1023): casi al mínimo = silencio.
static constexpr int BUZZER_PIN = 14;
static constexpr int MUTE_KNOB_THRESHOLD = 100;

void begin()
{
    pinMode(BUZZER_PIN, OUTPUT);
}

bool is_muted()
{
    return analogRead(A0) < MUTE_KNOB_THRESHOLD;
}
#else
static constexpr int BUZZER_PIN = 25;
static constexpr int MUTE_SWITCH_PIN = 26;

void begin()
{
    pinMode(BUZZER_PIN, OUTPUT);
    pinMode(MUTE_SWITCH_PIN, INPUT_PULLUP);
}

bool is_muted()
{
    return digitalRead(MUTE_SWITCH_PIN) == LOW;
}
#endif

void play_startup()
{
    tone(BUZZER_PIN, 2000, 80);
}

void update_alert(bool active, bool muted)
{
    if (active && !muted) {
        tone(BUZZER_PIN, 2500, 120);
    } else {
        stop();
    }
}

void stop()
{
    noTone(BUZZER_PIN);
}
}
