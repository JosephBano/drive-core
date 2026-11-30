#ifndef DRIVECORE_OBD_H
#define DRIVECORE_OBD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    // Solicita un PID del modo 01. Devuelve la longitud del payload, o cero si falla.
    size_t (*request_pid)(void *context, uint8_t pid, uint8_t *response, size_t capacity);
    void *context;
} obd_transport_t;

// Payloads de aplicación OBD-II, después de retirar la envoltura de transporte.
bool obd_decode(uint8_t pid, const uint8_t *response, size_t length, double *value);
size_t obd_simulate(unsigned step, const uint8_t request[2], uint8_t response[4]);

// Implementación de request_pid cuyo contexto apunta al paso de simulación (unsigned).
size_t obd_simulated_request_pid(void *context, uint8_t pid, uint8_t *response, size_t capacity);

// Decodifica códigos de avería DTC del servicio OBD-II 03 (respuesta 0x43 ...).
// Cada DTC se formatea como "P0118" (6 bytes incluyendo '\0').
// Devuelve el número de DTCs válidos encontrados, o -1 si la respuesta es inválida.
int obd_decode_dtcs(const uint8_t *response, size_t length, char out_dtcs[][6], size_t max_dtcs);

// Simula una respuesta del servicio 03 (0x43 ...) según el paso actual.
size_t obd_simulate_dtcs(unsigned step, uint8_t *response, size_t max_length);

#endif
