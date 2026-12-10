#ifndef DRIVECORE_ELM327_ADAPTER_H
#define DRIVECORE_ELM327_ADAPTER_H

#include "elm327_session.h"
#include "vehicle_adapter.h"

typedef struct {
    elm327_link_t link;
    elm327_session_t session;
} elm327_adapter_t;

// Inicializa el adaptador y devuelve su interfaz. El adaptador queda en la misma
// dirección mientras el cliente lo usa. Sin exchange la interfaz no es válida.
vehicle_adapter_t elm327_adapter_init(elm327_adapter_t *adapter,
                                     bool (*exchange)(void *context, const char *command,
                                                      char *response, size_t capacity,
                                                      uint32_t timeout_ms),
                                     void *exchange_context);

#endif
