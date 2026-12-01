#ifndef DRIVECORE_HAL_AUDIO_H
#define DRIVECORE_HAL_AUDIO_H

namespace hal_audio {
void begin();
bool is_muted();
void play_startup();
void update_alert(bool active, bool muted);
void stop();
}

#endif
