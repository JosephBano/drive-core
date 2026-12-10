#include "elm327_adapter.h"

#include <string.h>

static vehicle_connection_t ensure(void *context, uint32_t now, obd_protocol_t preferred,
                                   uint32_t *retry_ms)
{
    elm327_session_t *session = &((elm327_adapter_t *)context)->session;
    if (session->connected) {
        return VEHICLE_READY;
    }
    const unsigned failures = session->failures;
    session->preferred = preferred;
    if (elm327_session_ensure(session, now)) {
        return VEHICLE_CONNECTED;
    }
    if (session->failures == failures) {
        return VEHICLE_WAIT;
    }
    if (retry_ms) {
        *retry_ms = elm327_session_backoff_ms(session);
    }
    return VEHICLE_UNAVAILABLE;
}

static void suspend(void *context)
{
    elm327_session_suspend(&((elm327_adapter_t *)context)->session);
}

static bool identify(void *context, const obd_transport_t *transport, vehicle_identity_t *identity)
{
    elm327_session_t *session = &((elm327_adapter_t *)context)->session;
    if (!identity || !elm327_session_identify(session, transport)) {
        return false;
    }
    identity->protocol = session->protocol;
    memcpy(identity->vin, session->vin, sizeof identity->vin);
    return true;
}

static bool lost(void *context)
{
    return elm327_session_lost(&((elm327_adapter_t *)context)->session);
}

static bool report_sample(void *context, bool ok, uint32_t now)
{
    elm327_session_t *session = &((elm327_adapter_t *)context)->session;
    elm327_session_report(session, ok, now);
    return session->connected;
}

static bool read_voltage(void *context, double *volts)
{
    return elm327_read_voltage(&((elm327_adapter_t *)context)->link, volts);
}

static bool name(void *context, char *buffer, size_t capacity)
{
    return elm327_read_name(&((elm327_adapter_t *)context)->link, buffer, capacity);
}

static const char *error(void *context)
{
    const elm327_link_t *link = &((elm327_adapter_t *)context)->link;
    switch (link->link_failed ? ELM327_ERR_LINK : link->last_status) {
    case ELM327_OK: return "OK";
    case ELM327_ERR_EMPTY: return "respuesta vacía";
    case ELM327_ERR_NO_DATA: return "NO DATA";
    case ELM327_ERR_STOPPED: return "STOPPED";
    case ELM327_ERR_UNABLE_TO_CONNECT: return "UNABLE TO CONNECT";
    case ELM327_ERR_BUS_ERROR: return "error de bus";
    case ELM327_ERR_UNKNOWN_CMD: return "comando desconocido";
    case ELM327_ERR_FORMAT: return "formato inválido";
    case ELM327_ERR_OVERFLOW: return "respuesta demasiado larga";
    case ELM327_ERR_LINK: return "el adaptador no responde";
    }
    return "?";
}

vehicle_adapter_t elm327_adapter_init(elm327_adapter_t *adapter,
                                     bool (*exchange)(void *context, const char *command,
                                                      char *response, size_t capacity,
                                                      uint32_t timeout_ms),
                                     void *exchange_context)
{
    if (!adapter || !exchange) {
        return (vehicle_adapter_t){0};
    }
    adapter->link = (elm327_link_t)ELM327_LINK(exchange, exchange_context);
    elm327_session_init(&adapter->session, &adapter->link, OBD_PROTOCOL_UNKNOWN,
                        ELM327_SESSION_BACKOFF_BASE_MS, ELM327_SESSION_BACKOFF_MAX_MS);
    return (vehicle_adapter_t){
        .context = adapter,
        .transport = elm327_transport(&adapter->link),
        .ensure = ensure,
        .suspend = suspend,
        .identify = identify,
        .lost = lost,
        .report_sample = report_sample,
        .read_voltage = read_voltage,
        .name = name,
        .error = error,
    };
}
