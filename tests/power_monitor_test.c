// Pruebas de la máquina de reposo (M0.6, issue #10) con entradas y reloj simulados.

#include "power_monitor.h"

#include <assert.h>
#include <stddef.h>

static const power_config_t config = POWER_CONFIG_DEFAULT;

static power_input_t running(double rpm, double volts)
{
    return (power_input_t){.obd_ok = true, .rpm = rpm, .has_voltage = true, .voltage_v = volts};
}

static power_input_t silent(double volts)
{
    return (power_input_t){.obd_tried = true, .voltage_tried = true, .has_voltage = volts > 0.0,
                           .voltage_v = volts};
}

// Muestra sin respuesta OBD con el voltaje dado (0 = el adaptador no informa voltaje).
#define SILENT(volts)                                                                         \
    (&(power_input_t){.obd_tried = true, .voltage_tried = true, .has_voltage = (volts) > 0.0, \
                      .voltage_v = (volts)})

static void check_config(void)
{
    power_monitor_t m;
    power_config_t bad = config;
    bad.wake_voltage_v = bad.off_voltage_v - 0.1; // sin histéresis
    assert(!power_monitor_init(&m, &bad));
    bad = config;
    bad.silent_samples = 0;
    assert(!power_monitor_init(&m, &bad));
    power_config_t no_voltage = config;
    no_voltage.voltage_probe_ms = 0;
    assert(power_monitor_init(&m, &no_voltage));
    assert(power_monitor_init(&m, &config));
    assert(m.state == POWER_ACTIVE);
    assert(power_monitor_next(&m, 0) == POWER_ACTION_SAMPLE);
}

// Ralentí con desempañador, luces bajas y luz de lectura (Aveo): 11,9 V con el motor en
// marcha. El voltaje solo no debe dormir al dispositivo.
static void check_low_voltage_engine_running(void)
{
    power_monitor_t m;
    power_monitor_init(&m, &config);
    for (uint32_t t = 0; t < 300000; t += 1000) {
        power_monitor_update(&m, &(power_input_t){.obd_ok = true, .rpm = 805.0,
                                                  .has_voltage = true, .voltage_v = 11.9}, t);
        assert(m.state == POWER_ACTIVE);
    }
}

// Alternador cargando: aunque el OBD calle (adaptador con fallos), no es motor apagado.
static void check_silence_while_charging(void)
{
    power_monitor_t m;
    power_monitor_init(&m, &config);
    for (uint32_t t = 0; t < 300000; t += 1000) {
        power_monitor_update(&m, &(power_input_t){.obd_tried = true, .has_voltage = true,
                                                  .voltage_v = 14.1}, t);
        assert(m.state == POWER_ACTIVE);
    }
    // Una lectura GNSS (sin voltaje ni OBD) no reemplaza al voltaje de carga ya visto.
    power_monitor_update(&m, &(power_input_t){.has_speed = true, .speed_kmh = 2.0}, 300000);
    assert(m.state == POWER_ACTIVE);
}

// Motor apagado con el contacto puesto (Aveo, 2026-12-07): la ECU responde RPM 0 y 11,3 V.
static void check_ignition_on_engine_off(void)
{
    power_monitor_t m;
    power_monitor_init(&m, &config);
    power_input_t idle = running(805.0, 13.9);
    power_monitor_update(&m, &idle, 0);

    power_input_t off = running(0.0, 11.3);
    assert(power_monitor_update(&m, &off, 1000) == POWER_SUSPECT_OFF);
    // Un arranque a mitad de la sospecha la cancela.
    assert(power_monitor_update(&m, &idle, 5000) == POWER_ACTIVE);

    uint32_t t = 10000;
    assert(power_monitor_update(&m, &off, t) == POWER_SUSPECT_OFF);
    for (; t < 10000 + config.confirm_ms; t += 1000) {
        assert(m.state == POWER_SUSPECT_OFF);
        assert(power_monitor_next(&m, t) == POWER_ACTION_SAMPLE);
        power_monitor_update(&m, &off, t);
    }
    assert(power_monitor_update(&m, &off, t) == POWER_SLEEP);
    assert(power_monitor_next(&m, t) == POWER_ACTION_WAIT); // nada de OBD

    // En reposo solo ATRV, que no despierta al vehículo.
    t += config.voltage_probe_ms;
    assert(power_monitor_next(&m, t) == POWER_ACTION_PROBE_VOLTAGE);
    assert(power_monitor_update(&m, &(power_input_t){.has_voltage = true, .voltage_v = 11.4}, t) ==
           POWER_SLEEP);
    assert(power_monitor_next(&m, t) == POWER_ACTION_WAIT);
    assert(power_monitor_next(&m, t + config.voltage_probe_ms - 1) == POWER_ACTION_WAIT);

    // Arranque: el alternador sube el voltaje y despierta.
    t += config.voltage_probe_ms;
    assert(power_monitor_next(&m, t) == POWER_ACTION_PROBE_VOLTAGE);
    assert(power_monitor_update(&m, &(power_input_t){.has_voltage = true, .voltage_v = 14.0}, t) ==
           POWER_ACTIVE);
    assert(power_monitor_next(&m, t) == POWER_ACTION_SAMPLE);
}

static uint32_t sleep_at(power_monitor_t *m, double volts)
{
    uint32_t t = 0;
    for (unsigned i = 0; i < m->config.silent_samples; ++i) {
        power_monitor_update(m, SILENT(volts), t += 1000);
    }
    power_monitor_update(m, NULL, t += m->config.confirm_ms);
    assert(m->state == POWER_SLEEP);
    return t;
}

static power_state_t probe(power_monitor_t *m, uint32_t *t, double volts)
{
    *t += m->config.voltage_probe_ms;
    assert(power_monitor_next(m, *t) == POWER_ACTION_PROBE_VOLTAGE);
    return power_monitor_update(m, &(power_input_t){.has_voltage = true, .voltage_v = volts}, *t);
}

// Aveo, 2026-12-07: con la batería baja y cargas, en ralentí el alternador solo llegó a
// 12,6 V. Despierta el salto de voltaje, no el umbral absoluto.
static void check_wake_on_voltage_rise(void)
{
    power_monitor_t m;
    power_monitor_init(&m, &config);
    uint32_t t = sleep_at(&m, 11.3);
    // Lecturas reales cada 10 s: llave quitada (11,3 → 11,5) y arranque (12,0 → 12,5).
    const double before[] = {11.3, 11.3, 11.4, 11.5, 11.5, 11.5, 11.5};
    for (size_t i = 0; i < sizeof before / sizeof before[0]; ++i) {
        assert(probe(&m, &t, before[i]) == POWER_SLEEP);
    }
    assert(probe(&m, &t, 11.8) == POWER_SLEEP); // +0,3 V: no basta
    assert(probe(&m, &t, 12.0) == POWER_ACTIVE); // +0,5 V sobre el mínimo de 30 s

    // Recuperación lenta de la batería tras quitar cargas (0,1 V por lectura cada 20 s):
    // no despierta, aunque suba más de 0,4 V en total.
    power_monitor_init(&m, &config);
    t = sleep_at(&m, 11.3);
    double v = 11.3;
    for (int i = 0; i < 12; ++i) {
        assert(probe(&m, &t, v) == POWER_SLEEP);
        assert(probe(&m, &t, v) == POWER_SLEEP);
        v += 0.1;
    }
    // Una lectura fallida no borra la ventana ni despierta.
    t += config.voltage_probe_ms;
    assert(power_monitor_next(&m, t) == POWER_ACTION_PROBE_VOLTAGE);
    assert(power_monitor_update(&m, &(power_input_t){.voltage_tried = true}, t) == POWER_SLEEP);

    // Subida lenta hasta el umbral absoluto: despierta por los 13,2 V.
    power_monitor_init(&m, &config);
    t = sleep_at(&m, 12.9);
    assert(probe(&m, &t, 13.0) == POWER_SLEEP);
    assert(probe(&m, &t, 13.1) == POWER_SLEEP);
    assert(probe(&m, &t, 13.1) == POWER_SLEEP);
    assert(probe(&m, &t, 13.2) == POWER_ACTIVE);

    // El primer sondeo tras entrar compara con el último voltaje antes del reposo.
    power_monitor_init(&m, &config);
    t = sleep_at(&m, 11.4);
    assert(probe(&m, &t, 11.9) == POWER_ACTIVE);
}

// Simulación de apagado (criterio de aceptación): llave quitada en t0, la ECU calla y el
// voltaje cae a reposo. Con una muestra por segundo, M silencios caben dentro de los N s:
// se deja de consultar a los N s.
static void check_stop_querying_after_key_off(void)
{
    power_monitor_t m;
    power_monitor_init(&m, &config);
    const uint32_t key_off = 120000;
    uint32_t last_query = 0;
    unsigned queries_while_asleep = 0;

    for (uint32_t t = 0; t < key_off + 600000; t += 1000) {
        bool engine = t < key_off;
        power_action_t action = power_monitor_next(&m, t);
        if (action == POWER_ACTION_SAMPLE) {
            last_query = t;
            power_input_t in = engine ? running(810.0, 14.0) : silent(12.4);
            power_monitor_update(&m, &in, t);
        } else if (action == POWER_ACTION_PROBE_OBD) {
            ++queries_while_asleep;
        } else if (action == POWER_ACTION_PROBE_VOLTAGE) {
            power_monitor_update(&m, &(power_input_t){.has_voltage = true, .voltage_v = 12.4}, t);
        } else {
            power_monitor_update(&m, NULL, t);
        }
    }
    assert(m.state == POWER_SLEEP);
    assert(last_query >= key_off);
    assert(last_query - key_off <= config.confirm_ms);
    assert(queries_while_asleep == 0); // con voltaje disponible no se sondea el OBD
}

// Adaptador sin ATRV: basta el silencio OBD, y para despertar se sondea el OBD muy espaciado.
static void check_without_voltage(void)
{
    power_monitor_t m;
    power_monitor_init(&m, &config);
    uint32_t t = 0;
    power_monitor_update(&m, &(power_input_t){.obd_ok = true, .rpm = 800.0}, t);

    // Un fallo abre la sospecha, pero sin M fallos seguidos no hay reposo aunque pasen N s.
    for (unsigned i = 1; i < config.silent_samples; ++i) {
        assert(power_monitor_update(&m, SILENT(0.0), t += 1000) == POWER_SUSPECT_OFF);
    }
    assert(power_monitor_update(&m, NULL, t += config.confirm_ms) == POWER_SUSPECT_OFF);
    // Una respuesta con el motor en marcha la cancela y reinicia la cuenta.
    assert(power_monitor_update(&m, &(power_input_t){.obd_ok = true, .rpm = 800.0},
                                t += 1000) == POWER_ACTIVE);
    const uint32_t first = t + 1000;
    for (unsigned i = 0; i < config.silent_samples; ++i) {
        assert(power_monitor_update(&m, SILENT(0.0), t += 1000) == POWER_SUSPECT_OFF);
    }
    // Los N s cuentan desde el primer silencio, y corren aunque no lleguen muestras
    // (p. ej. durante la espera de reconexión).
    assert(power_monitor_update(&m, NULL, first + config.confirm_ms - 1) == POWER_SUSPECT_OFF);
    t = first + config.confirm_ms;
    assert(power_monitor_update(&m, NULL, t) == POWER_SLEEP);

    // Primero intenta ATRV; si no hay voltaje, el OBD se sondea cada obd_probe_ms.
    uint32_t slept = t;
    t += config.voltage_probe_ms;
    assert(power_monitor_next(&m, t) == POWER_ACTION_PROBE_VOLTAGE);
    power_monitor_update(&m, &(power_input_t){.voltage_tried = true}, t);
    assert(power_monitor_next(&m, t) == POWER_ACTION_WAIT);
    assert(power_monitor_next(&m, slept + config.obd_probe_ms - 1) != POWER_ACTION_PROBE_OBD);
    t = slept + config.obd_probe_ms;
    power_action_t action;
    while ((action = power_monitor_next(&m, t)) == POWER_ACTION_PROBE_VOLTAGE) {
        power_monitor_update(&m, &(power_input_t){.voltage_tried = true}, t);
    }
    assert(action == POWER_ACTION_PROBE_OBD);
    assert(power_monitor_update(&m, SILENT(0.0), t) == POWER_SLEEP);
    assert(power_monitor_next(&m, t) != POWER_ACTION_PROBE_OBD);
    t += config.obd_probe_ms;
    while ((action = power_monitor_next(&m, t)) == POWER_ACTION_PROBE_VOLTAGE) {
        power_monitor_update(&m, &(power_input_t){.voltage_tried = true}, t);
    }
    assert(action == POWER_ACTION_PROBE_OBD);
    // Responde con el motor en marcha: despierta.
    assert(power_monitor_update(&m, &(power_input_t){.obd_ok = true, .rpm = 790.0}, t) ==
           POWER_ACTIVE);

    // Sin sondeo OBD configurado: nunca consulta en reposo.
    power_config_t never = config;
    never.obd_probe_ms = 0;
    power_monitor_init(&m, &never);
    t = 0;
    for (unsigned i = 0; i < never.silent_samples; ++i) {
        power_monitor_update(&m, SILENT(0.0), t += 1000);
    }
    power_monitor_update(&m, NULL, t += never.confirm_ms);
    assert(m.state == POWER_SLEEP);
    for (uint32_t end = t + 3600000; t < end; t += 1000) {
        action = power_monitor_next(&m, t);
        assert(action != POWER_ACTION_PROBE_OBD && action != POWER_ACTION_SAMPLE);
        if (action == POWER_ACTION_PROBE_VOLTAGE) {
            power_monitor_update(&m, &(power_input_t){.voltage_tried = true}, t);
        }
    }
}

// El GNSS (que no toca el vehículo) también despierta si hay movimiento.
static void check_gnss_wake(void)
{
    power_monitor_t m;
    power_monitor_init(&m, &config);
    uint32_t t = 0;
    for (unsigned i = 0; i < config.silent_samples; ++i) {
        power_monitor_update(&m, SILENT(12.5), t += 1000);
    }
    power_monitor_update(&m, NULL, t += config.confirm_ms);
    assert(m.state == POWER_SLEEP);
    // Una lectura GNSS no es una muestra OBD fallida ni cancela la sospecha.
    power_monitor_t suspect;
    power_monitor_init(&suspect, &config);
    for (unsigned i = 0; i < config.silent_samples; ++i) {
        power_monitor_update(&suspect, SILENT(12.5), 1000 * (i + 1));
    }
    assert(suspect.state == POWER_SUSPECT_OFF);
    power_monitor_update(&suspect, &(power_input_t){.has_speed = true, .speed_kmh = 0.5}, 6000);
    assert(suspect.state == POWER_SUSPECT_OFF && suspect.silent_count == config.silent_samples);
    power_monitor_update(&suspect, &(power_input_t){.has_speed = true, .speed_kmh = 30.0}, 7000);
    assert(suspect.state == POWER_ACTIVE);

    assert(power_monitor_update(&m, &(power_input_t){.has_speed = true, .speed_kmh = 4.0}, t) ==
           POWER_SLEEP); // deriva del GPS parado
    assert(power_monitor_update(&m, &(power_input_t){.has_speed = true, .speed_kmh = 25.0}, t) ==
           POWER_ACTIVE);
}

static void check_clock_wrap(void)
{
    power_monitor_t m;
    power_monitor_init(&m, &config);
    // Llave quitada en el Aveo: cada intento tarda ~10 s (búsqueda de protocolo y espera de
    // reconexión), así que los N s pasan antes de los M silencios: duerme con el M-ésimo.
    // El plazo de N s vence antes de la vuelta y el M-ésimo silencio llega después.
    uint32_t t = UINT32_MAX - 45000;
    for (unsigned i = 1; i < config.silent_samples; ++i) {
        assert(power_monitor_update(&m, SILENT(11.7), t += 10000) == POWER_SUSPECT_OFF);
    }
    assert(power_monitor_update(&m, SILENT(11.7), t += 10000) == POWER_SLEEP);
    assert(t < 100000); // el reloj dio la vuelta
    assert(power_monitor_next(&m, t + 1) == POWER_ACTION_WAIT);
    assert(power_monitor_next(&m, t + config.voltage_probe_ms) == POWER_ACTION_PROBE_VOLTAGE);
}

// Bordes señalados en revisión (2026-12-08).
static void check_review_edges(void)
{
    power_monitor_t m;
    uint32_t t;

    // 1. El voltaje de antes de un reposo no sirve de referencia para el siguiente: si en el
    // ciclo despierto no se leyó voltaje, el primer sondeo no puede compararse con él.
    power_monitor_init(&m, &config);
    t = sleep_at(&m, 11.3);
    assert(power_monitor_update(&m, &(power_input_t){.has_speed = true, .speed_kmh = 30.0}, t) ==
           POWER_ACTIVE);
    for (unsigned i = 0; i < config.silent_samples; ++i) {
        power_monitor_update(&m, SILENT(0.0), t += 1000);
    }
    power_monitor_update(&m, NULL, t += config.confirm_ms);
    assert(m.state == POWER_SLEEP);
    assert(probe(&m, &t, 11.8) == POWER_SLEEP);

    // 2. Las lecturas GNSS (1 Hz, también entre el aviso de sondeo y su resultado) no hacen
    // creer que el adaptador no da voltaje: eso activaría sondeos OBD en reposo.
    power_monitor_init(&m, &config);
    t = sleep_at(&m, 12.0);
    const uint32_t slept = t;
    for (t = slept + 1000; t <= slept + 2 * config.obd_probe_ms; t += 1000) {
        power_action_t action = power_monitor_next(&m, t);
        assert(action != POWER_ACTION_PROBE_OBD);
        power_monitor_update(&m, &(power_input_t){.has_speed = true, .speed_kmh = 1.0}, t);
        if (action == POWER_ACTION_PROBE_VOLTAGE) {
            power_monitor_update(&m, &(power_input_t){.voltage_tried = true, .has_voltage = true,
                                                      .voltage_v = 12.0}, t);
        }
    }
    assert(m.state == POWER_SLEEP);

    // 3. Silencios con el vehículo en movimiento no cuentan: al detenerse, un silencio
    // abre la sospecha pero no basta para dormir.
    power_monitor_init(&m, &config);
    t = 0;
    for (unsigned i = 0; i < 2 * config.silent_samples; ++i) {
        power_monitor_update(&m, &(power_input_t){.obd_tried = true, .voltage_tried = true,
                                                  .has_voltage = true, .voltage_v = 12.0,
                                                  .has_speed = true, .speed_kmh = 40.0},
                             t += 1000);
        assert(m.state == POWER_ACTIVE);
    }
    assert(power_monitor_update(&m, SILENT(12.0), t += 1000) == POWER_SUSPECT_OFF);
    assert(power_monitor_update(&m, NULL, t += config.confirm_ms) == POWER_SUSPECT_OFF);
}

// Avanza de segundo en segundo hasta el siguiente ATRV de reposo (como mucho el tope).
static void next_voltage_probe(power_monitor_t *m, uint32_t *t)
{
    for (uint32_t end = *t + m->config.voltage_probe_max_ms; *t <= end; *t += 1000) {
        power_action_t action = power_monitor_next(m, *t);
        if (action == POWER_ACTION_PROBE_VOLTAGE) {
            return;
        }
        assert(action == POWER_ACTION_WAIT);
    }
    assert(!"sin ATRV antes del tope");
}

// Corte del enlace con el motor en marcha (Aveo, 2026-12-09): el adaptador se desconecta
// más de N s, el monitor duerme y, al volver, el alternador sigue en 12,5 V. Sin subida de
// voltaje, solo una consulta de RPM puede despertarlo.
static void check_link_outage(void)
{
    power_monitor_t m;
    power_monitor_init(&m, &config);
    uint32_t t = 0;
    for (; t < 10000; t += 1000) {
        power_monitor_update(&m, &(power_input_t){.obd_ok = true, .rpm = 800.0,
                                                  .voltage_tried = true, .has_voltage = true,
                                                  .voltage_v = 12.6}, t);
    }
    // Enlace caído: ni OBD ni voltaje.
    for (; m.state != POWER_SLEEP; t += 1000) {
        assert(power_monitor_next(&m, t) == POWER_ACTION_SAMPLE);
        power_monitor_update(&m, SILENT(0), t);
        assert(t < 60000);
    }
    // En reposo los ATRV siguen sin respuesta (cada vez más espaciados): no hay
    // comprobación todavía.
    for (unsigned i = 0; i < 3; ++i) {
        next_voltage_probe(&m, &t);
        power_monitor_update(&m, &(power_input_t){.voltage_tried = true}, t);
        assert(power_monitor_next(&m, t) == POWER_ACTION_WAIT);
    }
    // Vuelve el adaptador: 12,5 V no despierta, pero pide una sola consulta de RPM.
    next_voltage_probe(&m, &t);
    power_monitor_update(&m, &(power_input_t){.voltage_tried = true, .has_voltage = true,
                                              .voltage_v = 12.5}, t);
    assert(m.state == POWER_SLEEP);
    assert(power_monitor_next(&m, t) == POWER_ACTION_PROBE_OBD);
    assert(power_monitor_next(&m, t) == POWER_ACTION_WAIT); // una sola vez

    // Si el motor gira, despierta.
    power_monitor_t running_case = m;
    power_monitor_update(&running_case, &(power_input_t){.obd_tried = true, .obd_ok = true,
                                                         .rpm = 800.0}, t);
    assert(running_case.state == POWER_ACTIVE);

    // Si no responde (llave quitada), sigue en reposo y no insiste mientras haya voltaje.
    power_monitor_update(&m, &(power_input_t){.obd_tried = true}, t);
    assert(m.state == POWER_SLEEP);
    for (uint32_t end = t + 900000; t < end; t += 1000) {
        power_action_t action = power_monitor_next(&m, t);
        assert(action != POWER_ACTION_PROBE_OBD);
        if (action == POWER_ACTION_PROBE_VOLTAGE) {
            power_monitor_update(&m, &(power_input_t){.voltage_tried = true, .has_voltage = true,
                                                      .voltage_v = 12.4}, t);
        }
    }
    assert(m.state == POWER_SLEEP);

    // Con el voltaje siempre disponible (llave quitada, adaptador encendido) no hay
    // comprobación: es el caso del 2026-12-07.
    power_monitor_t key_off;
    power_monitor_init(&key_off, &config);
    t = 0;
    power_monitor_update(&key_off, &(power_input_t){.obd_ok = true, .rpm = 800.0,
                                                    .voltage_tried = true, .has_voltage = true,
                                                    .voltage_v = 12.6}, t);
    for (t = 1000; key_off.state != POWER_SLEEP; t += 1000) {
        power_monitor_update(&key_off, SILENT(11.8), t);
    }
    for (uint32_t end = t + 900000; t < end; t += 1000) {
        power_action_t action = power_monitor_next(&key_off, t);
        assert(action != POWER_ACTION_PROBE_OBD);
        if (action == POWER_ACTION_PROBE_VOLTAGE) {
            power_monitor_update(&key_off, &(power_input_t){.voltage_tried = true,
                                                            .has_voltage = true,
                                                            .voltage_v = 11.8}, t);
        }
    }

    // Sin sondeo periódico (obd_probe_ms = 0) la comprobación tras un corte se hace igual.
    power_config_t no_probe = config;
    no_probe.obd_probe_ms = 0;
    power_monitor_t q;
    power_monitor_init(&q, &no_probe);
    for (t = 0; q.state != POWER_SLEEP; t += 1000) {
        power_monitor_update(&q, SILENT(0), t);
    }
    t += no_probe.voltage_probe_ms;
    assert(power_monitor_next(&q, t) == POWER_ACTION_PROBE_VOLTAGE);
    power_monitor_update(&q, &(power_input_t){.voltage_tried = true, .has_voltage = true,
                                              .voltage_v = 12.5}, t);
    assert(power_monitor_next(&q, t) == POWER_ACTION_PROBE_OBD);

    // El voltaje vuelve ya de carga (13,8 V): despierta en esa misma lectura. La consulta
    // pendiente no debe quedar para el siguiente reposo.
    power_monitor_t w;
    power_monitor_init(&w, &config);
    for (t = 0; w.state != POWER_SLEEP; t += 1000) {
        power_monitor_update(&w, SILENT(0), t);
    }
    t += config.voltage_probe_ms;
    assert(power_monitor_next(&w, t) == POWER_ACTION_PROBE_VOLTAGE);
    power_monitor_update(&w, &(power_input_t){.voltage_tried = true, .has_voltage = true,
                                              .voltage_v = 13.8}, t);
    assert(w.state == POWER_ACTIVE);
    for (t += 1000; w.state != POWER_SLEEP; t += 1000) {
        power_monitor_update(&w, SILENT(11.8), t);
    }
    for (uint32_t end = t + 60000; t < end; t += 1000) {
        power_action_t action = power_monitor_next(&w, t);
        assert(action != POWER_ACTION_PROBE_OBD);
        if (action == POWER_ACTION_PROBE_VOLTAGE) {
            power_monitor_update(&w, &(power_input_t){.voltage_tried = true, .has_voltage = true,
                                                      .voltage_v = 11.8}, t);
        }
    }
}

// En reposo con el adaptador ausente, el ATRV se espacia (10, 10, 20, 30, 30 s): cada
// intento abre la conexión. Al volver el voltaje recupera el periodo normal.
static void check_voltage_probe_backoff(void)
{
    power_config_t config = POWER_CONFIG_DEFAULT;
    config.obd_probe_ms = 0;
    power_monitor_t m;
    assert(power_monitor_init(&m, &config));
    uint32_t t = sleep_at(&m, 12.4);
    const power_input_t missing = {.voltage_tried = true};
    const uint32_t waits[] = {10000, 10000, 20000, 30000, 30000};
    for (unsigned i = 0; i < sizeof waits / sizeof waits[0]; ++i) {
        assert(power_monitor_next(&m, t + waits[i] - 1) == POWER_ACTION_WAIT);
        t += waits[i];
        assert(power_monitor_next(&m, t) == POWER_ACTION_PROBE_VOLTAGE);
        power_monitor_update(&m, &missing, t);
    }
    t += 30000;
    assert(power_monitor_next(&m, t) == POWER_ACTION_PROBE_VOLTAGE);
    power_monitor_update(&m, &(power_input_t){.voltage_tried = true, .has_voltage = true,
                                              .voltage_v = 12.4}, t);
    assert(power_monitor_next(&m, t) == POWER_ACTION_PROBE_OBD); // volvió tras un corte
    power_monitor_update(&m, &(power_input_t){.obd_tried = true}, t);
    assert(power_monitor_next(&m, t + config.voltage_probe_ms - 1) == POWER_ACTION_WAIT);
    t += config.voltage_probe_ms;
    assert(power_monitor_next(&m, t) == POWER_ACTION_PROBE_VOLTAGE);
    // Un nuevo fallo tras recuperarse empieza otra vez desde el periodo normal.
    power_monitor_update(&m, &missing, t);
    assert(power_monitor_next(&m, t + config.voltage_probe_ms) == POWER_ACTION_PROBE_VOLTAGE);

    // Sin tope (0) el periodo no cambia.
    config.voltage_probe_max_ms = 0;
    assert(power_monitor_init(&m, &config));
    t = sleep_at(&m, 12.4);
    for (unsigned i = 0; i < 4; ++i) {
        t += config.voltage_probe_ms;
        assert(power_monitor_next(&m, t) == POWER_ACTION_PROBE_VOLTAGE);
        power_monitor_update(&m, &missing, t);
    }
}

// Adaptador sin sensor de voltaje (voltage_probe_ms = 0): en reposo nunca pide voltaje y
// solo sondea OBD cada obd_probe_ms.
static void check_without_voltage_probe(void)
{
    power_config_t no_voltage = config;
    no_voltage.voltage_probe_ms = 0;
    power_monitor_t m;
    assert(power_monitor_init(&m, &no_voltage));
    uint32_t t = 0;
    assert(power_monitor_update(&m, &(power_input_t){.obd_ok = true, .rpm = 800.0}, t) ==
           POWER_ACTIVE);
    assert(power_monitor_update(&m, &(power_input_t){.obd_ok = true, .rpm = 0.0}, t += 1000) ==
           POWER_SUSPECT_OFF);
    assert(power_monitor_update(&m, NULL, t += no_voltage.confirm_ms) == POWER_SLEEP);

    const uint32_t slept = t;
    for (uint32_t step = 1000; step < no_voltage.obd_probe_ms; step += 1000) {
        assert(power_monitor_next(&m, slept + step) == POWER_ACTION_WAIT);
    }
    assert(m.voltage_misses == 0);
    t = slept + no_voltage.obd_probe_ms;
    assert(power_monitor_next(&m, t) == POWER_ACTION_PROBE_OBD);
    assert(power_monitor_update(&m, &(power_input_t){.obd_ok = true, .rpm = 0.0}, t) ==
           POWER_SLEEP);
    assert(power_monitor_next(&m, t + no_voltage.obd_probe_ms - 1) == POWER_ACTION_WAIT);
    t += no_voltage.obd_probe_ms;
    assert(power_monitor_next(&m, t) == POWER_ACTION_PROBE_OBD);
    assert(power_monitor_update(&m, &(power_input_t){.obd_ok = true, .rpm = 900.0}, t) ==
           POWER_ACTIVE);
}

int main(void)
{
    check_config();
    check_low_voltage_engine_running();
    check_silence_while_charging();
    check_ignition_on_engine_off();
    check_stop_querying_after_key_off();
    check_wake_on_voltage_rise();
    check_without_voltage();
    check_without_voltage_probe();
    check_gnss_wake();
    check_clock_wrap();
    check_review_edges();
    check_link_outage();
    check_voltage_probe_backoff();
    assert(power_state_name(POWER_SLEEP)[0] != '\0');
    return 0;
}
