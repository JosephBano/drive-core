#include "obd_policy.h"

#ifdef ESP_PLATFORM
#include "esp_log.h"
#define LOG_REJECTED(service) \
    ESP_LOGW("obd_policy", "servicio 0x%02X bloqueado por la política", (unsigned)(service))
#elif defined(DRIVECORE_OBD_POLICY_SILENT)
// Pruebas que recorren los 256 servicios: el rechazo se sigue contando.
#define LOG_REJECTED(service) ((void)(service))
#else
#include <stdio.h>
#define LOG_REJECTED(service) \
    fprintf(stderr, "[obd_policy] servicio 0x%02X bloqueado por la política\n", (unsigned)(service))
#endif

static unsigned long rejected_count;

bool obd_service_allowed(uint8_t service)
{
    switch (service) {
    case 0x01: // Datos actuales
    case 0x02: // Freeze frame
    case 0x03: // DTC almacenados
    case 0x07: // DTC pendientes
    case 0x09: // Información del vehículo
    case 0x0A: // DTC permanentes
        return true;
#if DRIVECORE_OBD_EXTENDED_SERVICES
    case 0x19: // UDS ReadDTCInformation
    case 0x21: // KWP2000 ReadDataByLocalIdentifier
    case 0x22: // UDS ReadDataByIdentifier
        return true;
#endif
    default:
        return false;
    }
}

bool obd_policy_authorize(uint8_t service)
{
    if (obd_service_allowed(service)) {
        return true;
    }
    ++rejected_count;
    LOG_REJECTED(service);
    return false;
}

unsigned long obd_policy_rejected_count(void)
{
    return rejected_count;
}
