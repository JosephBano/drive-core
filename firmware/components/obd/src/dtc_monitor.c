#include "dtc_monitor.h"

#include <string.h>

enum {
    NRC_SERVICE_NOT_SUPPORTED = 0x11,
    NRC_SUBFUNCTION_NOT_SUPPORTED = 0x12,
    // Todas las ECU: hasta ~18 mensajes de línea K o ~62 DTC en CAN.
    RESPONSE_CAPACITY = 128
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

static bool is_not_supported(const uint8_t *negative)
{
    return negative[2] == NRC_SERVICE_NOT_SUPPORTED ||
           negative[2] == NRC_SUBFUNCTION_NOT_SUPPORTED;
}

// Agrega un código que no esté ya: dos ECU pueden informar el mismo.
static void add_code(dtc_list_t *list, const char code[6])
{
    for (size_t i = 0; i < list->count; ++i) {
        if (strcmp(list->codes[i], code) == 0) {
            return;
        }
    }
    if (list->count < DTC_MONITOR_MAX_CODES) {
        memcpy(list->codes[list->count++], code, sizeof list->codes[0]);
    }
    ++list->total;
}

// Lee un servicio y actualiza la lista con los DTC de todas las ECU. Devuelve false si la
// lectura falló (aunque sea la de una sola) y la lista conserva su valor anterior.
static bool read_list(const obd_transport_t *transport, uint8_t service, dtc_list_t *list)
{
    uint8_t buffer[RESPONSE_CAPACITY];
    obd_reply_t replies[OBD_MAX_ECUS];
    size_t count = 0;
    obd_status_t status =
        obd_request_all(transport, service, NULL, 0, buffer, sizeof buffer, replies, &count);

    if (status == OBD_ERR_NEGATIVE) {
        for (size_t i = 0; i < count; ++i) {
            if (!is_not_supported(buffer + replies[i].offset)) {
                return false;
            }
        }
        list->state = DTC_LIST_UNSUPPORTED;
        list->count = 0;
        list->total = 0;
        return true;
    }
    if (status != OBD_OK) {
        return false;
    }

    dtc_list_t read = {.state = DTC_LIST_OK};
    for (size_t i = 0; i < count; ++i) {
        char codes[DTC_MONITOR_MAX_CODES][6];
        int total = obd_decode_dtcs(buffer + replies[i].offset, replies[i].length, codes,
                                    DTC_MONITOR_MAX_CODES);
        if (total < 0) { // obd_request_all ya verificó que responde el servicio pedido
            return false;
        }
        for (int c = 0; c < total && c < DTC_MONITOR_MAX_CODES; ++c) {
            add_code(&read, codes[c]);
        }
        if (total > DTC_MONITOR_MAX_CODES) {
            read.total += (size_t)(total - DTC_MONITOR_MAX_CODES);
        }
    }
    *list = read;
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
