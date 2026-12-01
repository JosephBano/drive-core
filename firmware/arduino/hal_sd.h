#ifndef DRIVECORE_HAL_SD_H
#define DRIVECORE_HAL_SD_H

namespace hal_sd {
bool begin();
bool append_sample(const char *json_line);
}

#endif
