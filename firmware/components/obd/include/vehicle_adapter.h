#ifndef DRIVECORE_VEHICLE_ADAPTER_H
#define DRIVECORE_VEHICLE_ADAPTER_H

#include "obd.h"

typedef enum {
    VEHICLE_READY,       // la conexión sigue abierta
    VEHICLE_CONNECTED,   // conexión nueva; hay que redescubrir los PID
    VEHICLE_WAIT,        // espera antes del próximo intento
    VEHICLE_UNAVAILABLE, // el intento falló; retry_ms indica la espera
} vehicle_connection_t;

typedef struct {
    obd_protocol_t protocol;
    char vin[OBD_VIN_LENGTH + 1]; // vacío si el vehículo no lo informa
} vehicle_identity_t;

// El adaptador conserva su estado y la estrategia de conexión. El llamador conserva
// el contexto y el del transporte durante toda la vida del cliente OBD.
typedef struct {
    void *context;
    obd_transport_t transport;
    // retry_ms puede ser NULL; con VEHICLE_UNAVAILABLE recibe la espera hasta el reintento.
    vehicle_connection_t (*ensure)(void *context, uint32_t now_ms, obd_protocol_t preferred,
                                   uint32_t *retry_ms);
    void (*suspend)(void *context);

    // Las siguientes funciones son opcionales.
    // Identifica el vehículo tras una muestra correcta (el cliente la invoca hasta que
    // devuelve true una vez por conexión). El transporte ya aplica política y cadencia.
    bool (*identify)(void *context, const obd_transport_t *transport, vehicle_identity_t *identity);
    // Distingue una pérdida de comunicación de un PID sin datos. Si devuelve true y no
    // existe report_sample, el cliente suspende el adaptador para reconectar.
    bool (*lost)(void *context);
    // Informa si la muestra fue correcta. Devuelve true si la conexión sigue abierta.
    bool (*report_sample)(void *context, bool ok, uint32_t now_ms);
    // Si existe, mide el voltaje sin consultar el bus, incluso con la sesión suspendida.
    bool (*read_voltage)(void *context, double *volts);
    // Si devuelve true, escribe un nombre no vacío terminado en NUL en buffer (capacity > 0).
    bool (*name)(void *context, char *buffer, size_t capacity);
    // Descripción legible del último error; puede devolver NULL.
    const char *(*error)(void *context);
    bool simulated; // la telemetría identifica las muestras ficticias
} vehicle_adapter_t;

#endif
