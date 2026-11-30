#ifndef DRIVECORE_ELM327_H
#define DRIVECORE_ELM327_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    ELM327_OK = 0,
    ELM327_ERR_EMPTY,
    ELM327_ERR_NO_DATA,
    ELM327_ERR_STOPPED,
    ELM327_ERR_UNABLE_TO_CONNECT,
    ELM327_ERR_BUS_ERROR,
    ELM327_ERR_UNKNOWN_CMD,
    ELM327_ERR_FORMAT,
    ELM327_ERR_OVERFLOW
} elm327_status_t;

// Secuencia estándar de inicialización AT para adaptadores ELM327 / Vgate iCar Pro.
extern const char *const ELM327_INIT_COMMANDS[];
extern const size_t ELM327_INIT_COMMAND_COUNT;

// Parsea una respuesta ASCII de ELM327 (con espacios, CR/LF, eco opcional o prompt '>')
// y extrae los bytes hexadecimales del payload OBD-II.
elm327_status_t elm327_parse_hex_response(const char *raw,
                                          uint8_t *out_bytes,
                                          size_t max_bytes,
                                          size_t *out_len);

// Verifica si una respuesta a un comando AT de configuración contiene "OK".
bool elm327_is_ok_response(const char *raw);

#endif
