#include "dtc_monitor.h"

#include <string.h>

enum {
    NRC_SERVICE_NOT_SUPPORTED = 0x11,
    NRC_SUBFUNCTION_NOT_SUPPORTED = 0x12,
    // Hasta ~9 mensajes de línea K o ~31 DTC en CAN.
    RESPONSE_CAPACITY = 64
};

void dtc_monitor_init(dtc_monitor_t *monitor, uint32_t interval_ms, uint32_t retry_ms)
{
    if (!monitor) {
        return;
    }
    memset(monitor, 0, sizeof *monitor);
    monitor->interval_ms = interval_ms;
    monitor->retry_ms = retry_ms;
}

// Lee un servicio y actualiza la lista. Devuelve false si la lectura falló y la
// lista conserva su valor anterior.
static bool read_list(const obd_transport_t *transport, uint8_t service, dtc_list_t *list)
{
    uint8_t response[RESPONSE_CAPACITY];
    size_t length = 0;
    obd_status_t status =
        obd_request(transport, service, NULL, 0, response, sizeof response, &length);

    if (status == OBD_ERR_NEGATIVE && (response[2] == NRC_SERVICE_NOT_SUPPORTED ||
                                       response[2] == NRC_SUBFUNCTION_NOT_SUPPORTED)) {
        list->state = DTC_LIST_UNSUPPORTED;
        list->count = 0;
        list->total = 0;
        return true;
    }
    if (status != OBD_OK) {
        return false;
    }

    char codes[DTC_MONITOR_MAX_CODES][6];
    int total = obd_decode_dtcs(response, length, codes, DTC_MONITOR_MAX_CODES);
    if (total < 0) { // obd_request ya verificó que responde el servicio pedido
        return false;
    }
    list->state = DTC_LIST_OK;
    list->total = (size_t)total;
    list->count = list->total < DTC_MONITOR_MAX_CODES ? list->total : DTC_MONITOR_MAX_CODES;
    memcpy(list->codes, codes, list->count * sizeof codes[0]);
    return true;
}

bool dtc_monitor_poll(dtc_monitor_t *monitor, const obd_transport_t *transport, uint32_t now_ms)
{
    if (!monitor || !transport) {
        return false;
    }
    // Comparación con signo para tolerar la vuelta del contador.
    if (monitor->started && (int32_t)(now_ms - monitor->next_due_ms) < 0) {
        return false;
    }

    bool stored_ok = read_list(transport, OBD_SERVICE_STORED_DTCS, &monitor->stored);
    // 07 y 0A no adelantan el siguiente intento: muchos vehículos antiguos no los
    // implementan y responden NO DATA.
    read_list(transport, OBD_SERVICE_PENDING_DTCS, &monitor->pending);
    read_list(transport, OBD_SERVICE_PERMANENT_DTCS, &monitor->permanent);

    monitor->started = true;
    monitor->next_due_ms = now_ms + (stored_ok ? monitor->interval_ms : monitor->retry_ms);
    return true;
}
