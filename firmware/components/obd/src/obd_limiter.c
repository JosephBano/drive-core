#include "obd_limiter.h"

#include <string.h>

bool obd_limiter_init(obd_limiter_t *limiter, obd_transport_t inner, obd_clock_t clock,
                      uint32_t min_interval_ms, unsigned max_per_second)
{
    if (!limiter || !inner.request || !clock.now_ms || !clock.sleep_ms ||
        max_per_second > OBD_LIMITER_MAX_RATE) {
        return false;
    }
    memset(limiter, 0, sizeof *limiter);
    limiter->inner = inner;
    limiter->clock = clock;
    limiter->min_interval_ms = min_interval_ms;
    limiter->max_per_second = max_per_second;
    return true;
}

// Tiempo restante hasta deadline (0 si ya pasó); tolera la vuelta del contador. Nunca
// supera span: si pasaron más de ~24,8 días sin solicitudes, la resta con signo da la
// vuelta y sin el tope la siguiente esperaría días.
static uint32_t remaining(uint32_t deadline, uint32_t now, uint32_t span)
{
    int32_t diff = (int32_t)(deadline - now);
    if (diff <= 0) {
        return 0;
    }
    return (uint32_t)diff <= span ? (uint32_t)diff : 0;
}

uint32_t obd_limiter_wait_ms(const obd_limiter_t *limiter, uint32_t now_ms)
{
    if (!limiter) {
        return 0;
    }
    uint32_t wait = 0;
    if (limiter->has_last) {
        wait = remaining(limiter->last_end_ms + limiter->min_interval_ms, now_ms,
                         limiter->min_interval_ms);
    }
    if (limiter->max_per_second > 0 && limiter->start_count == limiter->max_per_second) {
        // La más antigua de la ventana está en next_start (anillo lleno).
        uint32_t oldest = limiter->starts[limiter->next_start];
        uint32_t window = remaining(oldest + 1000u, now_ms, 1000u);
        if (window > wait) {
            wait = window;
        }
    }
    return wait;
}

// Espera el turno y anota el inicio. false si se canceló: no se consulta al vehículo.
static bool begin(obd_limiter_t *limiter)
{
    limiter->cancelled = false;
    uint32_t now = limiter->clock.now_ms(limiter->clock.context);
    for (uint32_t wait = obd_limiter_wait_ms(limiter, now); wait > 0;
         wait = obd_limiter_wait_ms(limiter, now)) {
        if (!limiter->clock.sleep_ms(limiter->clock.context, wait)) {
            limiter->cancelled = true;
            return false;
        }
        now = limiter->clock.now_ms(limiter->clock.context);
    }

    if (limiter->max_per_second > 0) {
        limiter->starts[limiter->next_start] = now;
        limiter->next_start = (limiter->next_start + 1) % limiter->max_per_second;
        if (limiter->start_count < limiter->max_per_second) {
            ++limiter->start_count;
        }
    }
    return true;
}

static void finish(obd_limiter_t *limiter)
{
    limiter->last_end_ms = limiter->clock.now_ms(limiter->clock.context);
    limiter->has_last = true;
}

size_t obd_limiter_request(void *context, uint8_t service, const uint8_t *data, size_t data_len,
                           uint8_t *response, size_t capacity)
{
    obd_limiter_t *limiter = context;
    if (!limiter || !begin(limiter)) {
        return 0;
    }
    size_t length = limiter->inner.request(limiter->inner.context, service, data, data_len,
                                           response, capacity);
    finish(limiter);
    return length;
}

size_t obd_limiter_request_all(void *context, uint8_t service, const uint8_t *data,
                               size_t data_len, uint8_t *buffer, size_t capacity,
                               obd_reply_t *replies, size_t max_replies)
{
    obd_limiter_t *limiter = context;
    if (!limiter || !limiter->inner.request_all || !begin(limiter)) {
        return 0;
    }
    size_t count = limiter->inner.request_all(limiter->inner.context, service, data, data_len,
                                              buffer, capacity, replies, max_replies);
    finish(limiter);
    return count;
}

obd_transport_t obd_limiter_transport(obd_limiter_t *limiter)
{
    const obd_transport_t transport = {
        .request = obd_limiter_request,
        .context = limiter,
        .request_all = limiter && limiter->inner.request_all ? obd_limiter_request_all : NULL,
    };
    return transport;
}
