#ifndef DRIVECORE_HAL_STORAGE_IDF_H
#define DRIVECORE_HAL_STORAGE_IDF_H

#include <stdbool.h>

// Monta la microSD por SPI (CS=5, SCK=18, MISO=19, MOSI=23) en /sdcard con FATFS.
bool hal_storage_init(void);

// Abre /sdcard/telemetry.jsonl en modo append, escribe la línea y cierra el archivo
// inmediatamente (seguro ante cortes de energía y reposo).
bool hal_storage_append_line(const char *json_line);

bool hal_storage_is_ready(void);

#endif
