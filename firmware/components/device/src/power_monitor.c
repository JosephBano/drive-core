#include "power_monitor.h"

#include <string.h>

// Comparación con desborde del reloj de 32 bits (~49 días).
static bool reached(uint32_t now_ms, uint32_t at_ms)
{
    return (int32_t)(now_ms - at_ms) >= 0;
}

bool power_monitor_init(power_monitor_t *monitor, const power_config_t *config)
{
    if (!monitor || !config || config->silent_samples == 0 ||
        !(config->wake_voltage_v > config->off_voltage_v) || !(config->wake_rise_v > 0.0)) {
        return false;
    }
    memset(monitor, 0, sizeof *monitor);
    monitor->config = *config;
    monitor->state = POWER_ACTIVE;
    return true;
}

static void enter_active(power_monitor_t *monitor)
{
    monitor->state = POWER_ACTIVE;
    monitor->silent_count = 0;
    // El voltaje de antes del reposo no sirve de referencia para el próximo.
    monitor->has_last_voltage = false;
}

static void enter_sleep(power_monitor_t *monitor, uint32_t now_ms)
{
    monitor->state = POWER_SLEEP;
    monitor->recheck_engine = false;
    monitor->voltage_misses = 0;
    monitor->next_voltage_probe_ms = now_ms + monitor->config.voltage_probe_ms;
    monitor->next_obd_probe_ms = now_ms + monitor->config.obd_probe_ms;
    // La ventana empieza con el último voltaje antes del reposo.
    monitor->window_count = 0;
    if (monitor->has_last_voltage) {
        monitor->window_v[monitor->window_count++] = monitor->last_voltage_v;
    }
}

// Subida brusca respecto al mínimo de la ventana; después añade la lectura a la ventana.
static bool voltage_jump(power_monitor_t *monitor, double volts)
{
    bool jump = false;
    if (monitor->window_count > 0) {
        double low = monitor->window_v[0];
        for (unsigned i = 1; i < monitor->window_count; ++i) {
            low = monitor->window_v[i] < low ? monitor->window_v[i] : low;
        }
        // Margen por el redondeo de las lecturas de voltaje a 0,1 V.
        jump = volts - low >= monitor->config.wake_rise_v - 1e-6;
    }
    if (monitor->window_count == POWER_RISE_WINDOW) {
        for (unsigned i = 1; i < POWER_RISE_WINDOW; ++i) {
            monitor->window_v[i - 1] = monitor->window_v[i];
        }
        --monitor->window_count;
    }
    monitor->window_v[monitor->window_count++] = volts;
    return jump;
}

power_action_t power_monitor_next(power_monitor_t *monitor, uint32_t now_ms)
{
    if (!monitor) {
        return POWER_ACTION_WAIT;
    }
    if (monitor->state != POWER_SLEEP) {
        return POWER_ACTION_SAMPLE;
    }
    const power_config_t *c = &monitor->config;
    if (c->voltage_probe_ms > 0 && reached(now_ms, monitor->next_voltage_probe_ms)) {
        monitor->next_voltage_probe_ms = now_ms + c->voltage_probe_ms;
        return POWER_ACTION_PROBE_VOLTAGE;
    }
    if (monitor->recheck_engine) {
        // El adaptador volvió tras un corte: una sola solicitud para ver si el motor gira.
        monitor->recheck_engine = false;
        return POWER_ACTION_PROBE_OBD;
    }
    if (!monitor->voltage_seen && c->obd_probe_ms > 0 &&
        reached(now_ms, monitor->next_obd_probe_ms)) {
        monitor->next_obd_probe_ms = now_ms + c->obd_probe_ms;
        return POWER_ACTION_PROBE_OBD;
    }
    return POWER_ACTION_WAIT;
}

// Periodo del sondeo de voltaje en reposo tras `misses` lecturas seguidas sin respuesta.
static uint32_t voltage_probe_wait(const power_config_t *c, unsigned misses)
{
    uint32_t wait = c->voltage_probe_ms;
    for (unsigned i = 1; i < misses && wait < c->voltage_probe_max_ms; ++i) {
        wait = wait > c->voltage_probe_max_ms / 2 ? c->voltage_probe_max_ms : wait * 2;
    }
    return wait;
}

static power_state_t update_sleep(power_monitor_t *monitor, const power_input_t *in,
                                  uint32_t now_ms)
{
    const power_config_t *c = &monitor->config;
    // Solo una lectura de voltaje informa si el adaptador lo da (no una lectura GNSS).
    if (in->voltage_tried || in->has_voltage) {
        // El voltaje vuelve tras un corte del enlace (adaptador desconectado, Bluetooth
        // caído): el motor pudo arrancar mientras tanto. Con un alternador que no pasa de
        // 12,6 V no hay subida que lo delate (Aveo, 2026-12-09), así que se consulta RPM.
        if (in->has_voltage && !monitor->voltage_seen) {
            monitor->recheck_engine = true;
        }
        monitor->voltage_seen = in->has_voltage;
        if (in->has_voltage) {
            monitor->voltage_misses = 0;
        } else if (in->voltage_tried) {
            ++monitor->voltage_misses;
            monitor->next_voltage_probe_ms = now_ms + voltage_probe_wait(c, monitor->voltage_misses);
        }
    }

    bool charging = in->has_voltage &&
                    (in->voltage_v >= c->wake_voltage_v || voltage_jump(monitor, in->voltage_v));
    bool engine = in->obd_ok && in->rpm > 0.0;
    bool moving = in->has_speed && in->speed_kmh >= c->wake_speed_kmh;
    if (charging || engine || moving) {
        enter_active(monitor);
    }
    return monitor->state;
}

power_state_t power_monitor_update(power_monitor_t *monitor, const power_input_t *input,
                                   uint32_t now_ms)
{
    if (!monitor) {
        return POWER_ACTIVE;
    }
    const power_config_t *c = &monitor->config;

    if (monitor->state == POWER_SLEEP) {
        return input ? update_sleep(monitor, input, now_ms) : POWER_SLEEP;
    }

    if (input) {
        if (input->has_voltage) {
            monitor->last_voltage_v = input->voltage_v;
            monitor->has_last_voltage = true;
        }
        bool tried = input->obd_tried || input->obd_ok;
        bool moving = input->has_speed && input->speed_kmh >= c->wake_speed_kmh;
        if (input->voltage_tried || input->has_voltage) {
            monitor->voltage_seen = input->has_voltage;
        }
        if (moving) {
            // Silencios con el vehículo en marcha no indican motor apagado.
            monitor->silent_count = 0;
        } else if (tried) {
            monitor->silent_count = input->obd_ok ? 0 : monitor->silent_count + 1;
        }
        bool rpm_zero = input->obd_ok && input->rpm <= 0.0;
        // Sin voltaje informado decide solo el OBD.
        bool low_voltage = !input->has_voltage || input->voltage_v < c->off_voltage_v;
        // La sospecha empieza con el primer silencio (los N s corren desde ahí); el reposo
        // exige además M silencios seguidos. Con RPM = 0 basta que dure N s.
        bool suspect = (monitor->silent_count > 0 || rpm_zero) && low_voltage;

        if (moving || (tried && !suspect)) {
            monitor->state = POWER_ACTIVE;
        } else if (tried) {
            if (monitor->state == POWER_ACTIVE) {
                monitor->state = POWER_SUSPECT_OFF;
                monitor->suspect_since_ms = now_ms;
            }
            monitor->off_confirmed = rpm_zero || monitor->silent_count >= c->silent_samples;
        }
        // Una lectura GNSS sola (sin solicitud OBD) no cambia la sospecha.
    }

    if (monitor->state == POWER_SUSPECT_OFF && monitor->off_confirmed &&
        reached(now_ms, monitor->suspect_since_ms + c->confirm_ms)) {
        enter_sleep(monitor, now_ms);
    }
    return monitor->state;
}

const char *power_state_name(power_state_t state)
{
    switch (state) {
    case POWER_ACTIVE:
        return "activo";
    case POWER_SUSPECT_OFF:
        return "sospecha de apagado";
    case POWER_SLEEP:
        return "reposo";
    }
    return "?";
}
