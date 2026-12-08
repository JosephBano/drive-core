#ifndef DRIVECORE_PROTOCOL_MEMORY_H
#define DRIVECORE_PROTOCOL_MEMORY_H

// Protocolo aprendido por vehículo: la primera conexión busca (ATSP0) y las siguientes
// prueban directamente el último protocolo usado (ATSPAn). Se guarda como texto, una
// entrada por línea ("<VIN o -> <id de protocolo>"), en un archivo (herramienta) o en
// NVS (ESP32). Contiene VIN: es dato personal y no sale del dispositivo.

#include "elm327.h"
#include "obd.h"

#include <stdbool.h>
#include <stddef.h>

#define PROTOCOL_MEMORY_SLOTS 4

typedef struct {
    char vin[OBD_VIN_LENGTH + 1]; // "" para un vehículo sin VIN
    elm327_protocol_t protocol;
} protocol_memory_entry_t;

typedef struct {
    protocol_memory_entry_t entries[PROTOCOL_MEMORY_SLOTS]; // la más reciente primero
    size_t count;
} protocol_memory_t;

void protocol_memory_init(protocol_memory_t *memory);

// Protocolo del vehículo usado más recientemente; UNKNOWN si no hay ninguno.
elm327_protocol_t protocol_memory_preferred(const protocol_memory_t *memory);

// Registra el protocolo de un vehículo y lo pone primero. Devuelve true si la memoria
// cambió (hay que guardarla).
bool protocol_memory_remember(protocol_memory_t *memory, const char *vin,
                              elm327_protocol_t protocol);

// Serializa como snprintf.
int protocol_memory_format(const protocol_memory_t *memory, char *buffer, size_t size);

// Carga el texto e ignora las líneas inválidas. Devuelve true si cargó alguna entrada.
bool protocol_memory_parse(protocol_memory_t *memory, const char *text);

#endif
