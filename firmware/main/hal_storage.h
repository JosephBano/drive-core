#ifndef DRIVECORE_HAL_STORAGE_H
#define DRIVECORE_HAL_STORAGE_H

#include <stdbool.h>

// Monta la microSD por SPI (CS=5, SCK=18, MISO=19, MOSI=23) en /sdcard con FATFS.
bool hal_storage_init(void);

// Añade un registro JSONL y cierra el archivo para volcar la escritura a FATFS.
// Un fallo al abrir, escribir o cerrar suspende el registro hasta reiniciar.
bool hal_storage_append_line(const char *json_line);

// Crea el archivo con la sesión o añade una muestra al archivo del mismo viaje.
bool hal_storage_write_trip_line(const char *trip_id, bool session, const char *json_line);

// Indica si la tarjeta se montó correctamente y el registro sigue habilitado.
bool hal_storage_is_ready(void);

#endif
