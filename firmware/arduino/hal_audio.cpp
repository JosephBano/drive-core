#include "hal_audio.h"

#include <Arduino.h>

namespace hal_audio {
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
