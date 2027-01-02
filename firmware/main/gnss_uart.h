#ifndef DRIVECORE_GNSS_UART_H
#define DRIVECORE_GNSS_UART_H

#include "gnss_reader.h"

#include <stdbool.h>

// Receptor GNSS (ATGM336H) en el UART2: su TX va al GPIO 16. No se le envía nada. Una tarea
// propia lee las sentencias, así que no se pierden mientras el ciclo OBD espera al vehículo.
// Sin módulo conectado la tarea queda bloqueada, sin consumir CPU.
bool gnss_uart_init(void);

// Estado actual y, si fix no es NULL, la posición. Se puede llamar aunque init haya fallado.
gnss_state_t gnss_uart_get(gnss_fix_t *fix);

#endif
