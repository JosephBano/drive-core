#include "hal_sd.h"

#include <SD.h>

namespace hal_sd {
static constexpr int SD_CS_PIN = 5;
static bool ready = false;

bool begin()
{
    ready = SD.begin(SD_CS_PIN);
    return ready;
}

bool append_sample(const char *json_line)
{
    if (!ready) {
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
}
