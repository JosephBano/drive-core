#include "elm327_session.h"

#include <string.h>

void elm327_session_init(elm327_session_t *session, elm327_link_t *link,
                         elm327_protocol_t preferred, uint32_t backoff_base_ms,
                         uint32_t backoff_max_ms)
{
    if (!session) {
        return;
    }
    memset(session, 0, sizeof *session);
    session->link = link;
    session->preferred = preferred;
    session->backoff_base_ms = backoff_base_ms;
    session->backoff_max_ms = backoff_max_ms;
}

uint32_t elm327_session_backoff_ms(const elm327_session_t *session)
{
    if (!session || session->failures == 0) {
        return 0;
    }
    uint32_t wait = session->backoff_base_ms;
    for (unsigned i = 1; i < session->failures && wait < session->backoff_max_ms; ++i) {
        wait = wait > session->backoff_max_ms / 2 ? session->backoff_max_ms : wait * 2;
    }
    return wait < session->backoff_max_ms ? wait : session->backoff_max_ms;
}

static void fail(elm327_session_t *session, uint32_t now_ms)
{
    session->connected = false;
    session->identified = false;
    ++session->failures;
    session->retry_at_ms = now_ms + elm327_session_backoff_ms(session);
}

bool elm327_session_ensure(elm327_session_t *session, uint32_t now_ms)
{
    if (!session || !session->link) {
        return false;
    }
    if (session->connected) {
        return true;
    }
    if (session->failures > 0 && (int32_t)(now_ms - session->retry_at_ms) < 0) {
        return false; // esperando: no se toca el enlace
    }
    if (elm327_initialize(session->link) &&
        elm327_select_protocol(session->link, session->preferred, false)) {
        session->connected = true;
        return true;
    }
    fail(session, now_ms);
    return false;
}

bool elm327_session_lost(const elm327_session_t *session)
{
    if (!session || !session->link) {
        return true;
    }
    elm327_status_t status = session->link->last_status;
    return session->link->link_failed || status == ELM327_ERR_LINK ||
           status == ELM327_ERR_UNABLE_TO_CONNECT || status == ELM327_ERR_BUS_ERROR;
}

void elm327_session_report(elm327_session_t *session, bool sample_ok, uint32_t now_ms)
{
    if (!session || !session->link || !session->connected) {
        return;
    }
    if (sample_ok) {
        session->failures = 0;
        return;
    }
    if (elm327_session_lost(session)) {
        fail(session, now_ms);
    }
}

void elm327_session_suspend(elm327_session_t *session)
{
    if (session) {
        session->connected = false;
        session->identified = false;
        session->failures = 0;
    }
}

bool elm327_session_identify(elm327_session_t *session, const obd_transport_t *transport)
{
    if (!session || !session->link || !session->connected || session->identified) {
        return false;
    }
    elm327_protocol_t protocol;
    if (!elm327_detect_protocol(session->link, &protocol)) {
        return false;
    }
    session->protocol = protocol;
    session->preferred = protocol;
    // Sin VIN (NO DATA o 7F) el campo queda vacío: no es un error.
    obd_read_vin(transport, session->vin);
    session->identified = true;
    return true;
}
