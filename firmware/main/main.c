#include "alerts.h"
#include "bt_spp_stream.h"
#include "device_config.h"
#include "capture_log.h"
#include "elm327_adapter.h"
#include "elm327_capture.h"
#include "elm327_stream.h"
#include "gnss_uart.h"
#include "hal_buzzer.h"
#include "hal_display.h"
#include "hal_storage.h"
#include "obd_client.h"
#include "power_ctrl.h"
#include "simulated_vehicle.h"

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#define FIRMWARE_VERSION "idf"
#define SAMPLE_INTERVAL_MS 1000
#define DTC_INTERVAL_MS 60000
#define SIM_DTC_INTERVAL_MS 5000
#define SIM_ENGINE_GPIO GPIO_NUM_27
#define CONSOLE_UART UART_NUM_0
#define CONSOLE_HELP "MAC AA:BB:CC:DD:EE:FF | SIM | BT_SLEEP on|off | TELEMETRY 2|3 | CAPTURE on|off | STATUS"

static const char *TAG = "drivecore";

static device_config_t dev_cfg;
static unsigned active_telemetry_version = DEVICE_TELEMETRY_V2;
static elm327_stream_t spp_stream;
static elm327_adapter_t elm_adapter;
static elm327_capture_t elm_capture;
static capture_log_t capture_log;
static bool capture_ready;       // capture_log_init terminó bien
static bool capture_warned;      // ya se avisó del fallo
static uint32_t capture_trip;    // viajes en v2, que no los numera
static uint64_t boot_id;         // 0 = aún sin reservar
static obd_client_t obd_client;
static simulated_vehicle_t sim_vehicle;
static hal_display_status_t oled_status;
static char console_buf[128];
static size_t console_len = 0;
static char v3_line[TELEMETRY_V3_JSON_MAX];
static char device_id[sizeof "drivecore-000000000000"];

static uint32_t clock_now_ms(void *ctx)
{
    (void)ctx;
    return (uint32_t)(esp_timer_get_time() / 1000LL);
}

static void handle_console_line(const char *raw);

static void poll_console(void)
{
    uint8_t byte = 0;
    while (uart_read_bytes(CONSOLE_UART, &byte, 1, 0) == 1) {
        if (byte == '\n' || byte == '\r') {
            if (console_len > 0) {
                console_buf[console_len] = '\0';
                handle_console_line(console_buf);
                console_len = 0;
            }
        } else if (console_len + 1 < sizeof console_buf && isprint(byte)) {
            console_buf[console_len++] = (char)byte;
        }
    }
}

static bool clock_sleep_ms(void *ctx, uint32_t ms)
{
    (void)ctx;
    // En reposo permitimos bloques más largos para que tickless idle/light sleep actúe.
    uint32_t step = power_ctrl_is_sleeping() ? 500 : 50;
    uint32_t elapsed = 0;
    while (elapsed < ms) {
        uint32_t chunk = (ms - elapsed > step) ? step : (ms - elapsed);
        vTaskDelay(pdMS_TO_TICKS(chunk));
        elapsed += chunk;
        poll_console();
    }
    return true;
}

static bool read_gnss(void *ctx, gnss_fix_t *fix)
{
    (void)ctx;
    return gnss_uart_get(fix) == GNSS_FIX;
}

static void client_log(void *ctx, const char *text)
{
    (void)ctx;
    ESP_LOGI(TAG, "%s", text);
}

static void client_emit(void *ctx, const char *json)
{
    (void)ctx;
    puts(json);
    oled_status.sd_ready = hal_storage_append_line(json);
}

static void client_emit_trip(void *ctx, const char *trip_id, bool session, const char *json)
{
    (void)ctx;
    puts(json);
    oled_status.sd_ready = hal_storage_write_trip_line(trip_id, session, json);
}

static bool reserve_boot_id(void)
{
    uint32_t number;
    if (boot_id == 0 && device_config_reserve_telemetry_boot(&number)) {
        boot_id = ((uint64_t)number << 32) | esp_random();
    }
    return boot_id != 0;
}

static void capture_emit(void *ctx, const char *line, size_t length)
{
    (void)ctx;
    capture_log_add(&capture_log, line, length);
}

// Prepara la captura, o la reintenta si había fallado.
static void capture_start(void)
{
    const capture_limits_t limits = CAPTURE_LIMITS_DEFAULT;
    if (!capture_ready || capture_log.failed) {
        capture_warned = false;
        capture_ready = reserve_boot_id() &&
                        capture_log_init(&capture_log, hal_storage_capture_fs(), &limits);
    }
}

static const char *capture_status(void)
{
    if (!dev_cfg.capture) {
        return "off";
    }
    if (oled_status.simulated) {
        return "sim"; // sin ELM327 no hay intercambios
    }
    return capture_ready && !capture_log.failed ? "on" : "error";
}

// Antes de cada ciclo: en reposo no se captura (solo habría ATRV cada 10 s).
static void capture_before_step(void)
{
    elm_capture.enabled =
        dev_cfg.capture && capture_ready && obd_client.power.state != POWER_SLEEP;
    if (elm_capture.enabled) {
        char id[TELEMETRY_TRIP_ID_MAX + 1];
        if (!obd_client_trip_id(&obd_client, id)) {
            telemetry_format_trip_id(id, boot_id, capture_trip);
        }
        capture_log_set_trip(&capture_log, id);
    }
}

static void capture_after_step(bool was_sleeping)
{
    if (!was_sleeping && obd_client.power.state == POWER_SLEEP) {
        ++capture_trip;
    }
    if (dev_cfg.capture && !oled_status.simulated && !capture_warned &&
        !(capture_ready && capture_log_flush(&capture_log))) {
        capture_warned = true;
        ESP_LOGW(TAG, "Captura suspendida: falló la microSD o no hay espacio. La telemetría sigue.");
    }
}

static void restart(void)
{
    if (capture_ready) {
        capture_log_flush(&capture_log);
    }
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
}

static void print_status(void)
{
    char mac_text[18] = "ninguna (SIM)";
    if (dev_cfg.has_mac) {
        device_config_format_mac(dev_cfg.mac, mac_text);
    }
    printf("STATUS: mode=%s mac=%s bt=%s bt_sleep=%s telemetry=v%u telemetry_config=v%u "
           "capture=%s gnss=%s power=%s oled=%s sd=%s mute=%s heap=%lu\n",
           oled_status.simulated ? "SIM" : "BT_SPP",
           mac_text,
           bt_spp_stream_is_connected() ? "connected" : "disconnected",
           dev_cfg.bt_sleep ? "on" : "off",
           active_telemetry_version,
           (unsigned)dev_cfg.telemetry_version,
           capture_status(),
           gnss_state_name(gnss_uart_get(NULL)),
           power_ctrl_is_sleeping() ? "SLEEP" : "ACTIVE",
           hal_display_is_ready() ? "ok" : "missing",
           hal_storage_is_ready() ? "ok" : "missing",
           hal_buzzer_is_muted() ? "yes" : "no",
           (unsigned long)esp_get_free_heap_size());
}

static void handle_console_line(const char *raw)
{
    while (*raw && isspace((unsigned char)*raw)) {
        ++raw;
    }
    if (strncmp(raw, "MAC ", 4) == 0 || strncmp(raw, "mac ", 4) == 0) {
        uint8_t mac[6];
        if (!device_config_parse_mac(raw + 4, mac)) {
            puts("ERROR: formato esperado: MAC AA:BB:CC:DD:EE:FF");
            return;
        }
        if (device_config_save_mac(mac)) {
            puts("OK: MAC guardada en NVS; reiniciando en modo Bluetooth SPP...");
            restart();
        } else {
            puts("ERROR: no se pudo guardar la MAC en NVS.");
        }
    } else if (strcmp(raw, "SIM") == 0 || strcmp(raw, "sim") == 0) {
        if (device_config_clear_mac()) {
            puts("OK: MAC borrada; reiniciando en modo simulado...");
            restart();
        }
    } else if (strcmp(raw, "BT_SLEEP on") == 0 || strcmp(raw, "bt_sleep on") == 0) {
        dev_cfg.bt_sleep = true;
        device_config_save_bt_sleep(true);
        puts("OK: BT_SLEEP=on (desconecta BT SPP en reposo para light sleep profundo).");
    } else if (strcmp(raw, "BT_SLEEP off") == 0 || strcmp(raw, "bt_sleep off") == 0) {
        dev_cfg.bt_sleep = false;
        device_config_save_bt_sleep(false);
        puts("OK: BT_SLEEP=off (mantiene BT SPP en reposo con OLED OFF y DFS).");
    } else if (strncmp(raw, "TELEMETRY ", 10) == 0 || strncmp(raw, "telemetry ", 10) == 0) {
        const char *value = raw + 10;
        if (strcmp(value, "2") != 0 && strcmp(value, "3") != 0) {
            puts("Formato esperado: TELEMETRY 2|3");
            return;
        }
        const uint8_t version = (uint8_t)(value[0] - '0');
        if (version == dev_cfg.telemetry_version) {
            printf("OK: telemetría v%u configurada, v%u activa.\n",
                   (unsigned)version, active_telemetry_version);
        } else if (device_config_save_telemetry_version(version)) {
            printf("OK: telemetría v%u guardada en NVS. Reiniciando.\n", (unsigned)version);
            restart();
        } else {
            puts("ERROR: no se pudo guardar la versión en NVS.");
        }
    } else if (strcmp(raw, "CAPTURE on") == 0 || strcmp(raw, "capture on") == 0) {
        dev_cfg.capture = true;
        capture_start();
        printf("%s: CAPTURE=%s (la captura en la microSD contiene el VIN).\n",
               device_config_save_capture(true) ? "OK" : "ERROR: no se pudo guardar en NVS",
               capture_status());
    } else if (strcmp(raw, "CAPTURE off") == 0 || strcmp(raw, "capture off") == 0) {
        dev_cfg.capture = false;
        elm_capture.enabled = false;
        if (capture_ready) {
            capture_log_flush(&capture_log);
        }
        printf("%s: CAPTURE=off.\n",
               device_config_save_capture(false) ? "OK" : "ERROR: no se pudo guardar en NVS");
    } else if (strcmp(raw, "STATUS") == 0 || strcmp(raw, "status") == 0) {
        print_status();
    } else if (strcmp(raw, "HELP") == 0 || strcmp(raw, "help") == 0) {
        puts("Comandos: " CONSOLE_HELP);
    }
}

static void init_nvs(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Error iniciando NVS: %s", esp_err_to_name(err));
    }
}

static vehicle_adapter_t init_adapter(void)
{
    if (dev_cfg.has_mac) {
        if (bt_spp_stream_init(dev_cfg.mac)) {
            spp_stream = bt_spp_stream_interface();
            const elm327_capture_io_t capture_io = {
                .exchange = elm327_stream_exchange,
                .exchange_context = &spp_stream,
                .now_ms = clock_now_ms,
                .emit = capture_emit,
            };
            elm327_capture_init(&elm_capture, &capture_io);
            return elm327_adapter_init(&elm_adapter, elm327_capture_exchange, &elm_capture);
        }
        ESP_LOGE(TAG, "No se pudo inicializar Bluetooth SPP; cayendo a modo simulado.");
    }

    // La llave simulada queda en marcha si el pin no está conectado.
    const gpio_config_t engine_switch = {
        .pin_bit_mask = 1ULL << SIM_ENGINE_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&engine_switch);
    return simulated_vehicle_adapter(&sim_vehicle);
}

static bool try_enable_v3(obd_client_v3_t *v3)
{
    uint8_t mac[6];
    if (esp_efuse_mac_get_default(mac) != ESP_OK) {
        ESP_LOGE(TAG, "No se pudo obtener el identificador del dispositivo.");
        return false;
    }
    if (!reserve_boot_id()) {
        ESP_LOGE(TAG, "No se pudo reservar el número de arranque para v3 en NVS.");
        return false;
    }
    snprintf(device_id, sizeof device_id, "drivecore-%02x%02x%02x%02x%02x%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    *v3 = (obd_client_v3_t){
        .device_id = device_id,
        .firmware = esp_app_get_description()->version,
        .boot_id = boot_id,
        .emit = client_emit_trip,
        .buffer = v3_line,
        .size = sizeof v3_line,
    };
    if (!obd_client_enable_v3(&obd_client, v3)) {
        ESP_LOGE(TAG, "No se pudo activar telemetría v3.");
        return false;
    }
    return true;
}

static void run_client(vehicle_adapter_t adapter)
{
    const obd_client_config_t cfg = {
        SAMPLE_INTERVAL_MS, adapter.simulated ? SIM_DTC_INTERVAL_MS : DTC_INTERVAL_MS, false};
    const obd_clock_t clk = {clock_now_ms, clock_sleep_ms, NULL};
    const obd_client_io_t io = {client_log, client_emit, NULL, NULL};
    static const alerts_config_t demo_alerts = ALERTS_CONFIG_DEMO;

    if (!obd_client_init(&obd_client, &cfg, adapter, clk, io, NULL)) {
        ESP_LOGE(TAG, "obd_client_init falló.");
        return;
    }
    obd_client_set_gnss(&obd_client, read_gnss, NULL);

    obd_client_v3_t v3;
    if (dev_cfg.telemetry_version == DEVICE_TELEMETRY_V3) {
        if (try_enable_v3(&v3)) {
            active_telemetry_version = DEVICE_TELEMETRY_V3;
        } else {
            ESP_LOGW(TAG, "El registro y la consola continuarán con telemetría v2.");
        }
    }
    if (dev_cfg.capture && !adapter.simulated) {
        capture_start();
    }
    print_status();

    for (;;) {
        poll_console();
        if (adapter.simulated) {
            sim_vehicle.engine_on = gpio_get_level(SIM_ENGINE_GPIO) != 0;
            sim_vehicle.step = obd_client.sequence;
        }
        bool emitted = false;
        const bool was_sleeping = obd_client.power.state == POWER_SLEEP;
        capture_before_step();
        uint32_t wait_ms = obd_client_step(&obd_client, &emitted);
        capture_after_step(was_sleeping);
        const uint32_t step_done_ms = clock_now_ms(NULL);

        bool sleeping = obd_client.power.state == POWER_SLEEP;
        power_ctrl_set_sleep(sleeping);
        if (!adapter.simulated && sleeping && dev_cfg.bt_sleep && bt_spp_stream_is_connected()) {
            ESP_LOGI(TAG, "BT_SLEEP: cerrando enlace SPP durante reposo");
            bt_spp_stream_disconnect();
        }

        oled_status.audio_muted = hal_buzzer_is_muted();
        oled_status.bt_connected = bt_spp_stream_is_connected();
        oled_status.sleeping = sleeping;
        oled_status.engine_off_suspected = obd_client.power.state == POWER_SUSPECT_OFF;
        oled_status.protocol_label = adapter.simulated ? "SIM" : NULL;
        if (obd_client.identified && obd_client.identity.protocol != OBD_PROTOCOL_UNKNOWN) {
            oled_status.protocol_label = obd_protocol_label(obd_client.identity.protocol);
        }

        if (emitted) {
            const telemetry_sample_t *s = &obd_client.last_sample;
            oled_status.obd_reading = true;
            oled_status.obd_pulse = !oled_status.obd_pulse;
            oled_status.alert = alerts_evaluate(
                adapter.simulated ? &demo_alerts : NULL, s->rpm, s->coolant_c,
                obd_client.dtc.stored.count > 0 ? obd_client.dtc.stored.codes[0] : NULL);
            hal_buzzer_update_alert(oled_status.alert.active, oled_status.audio_muted);
        } else if (!obd_client.connected || obd_client.power.state != POWER_ACTIVE) {
            oled_status.obd_reading = false;
            oled_status.alert = (alert_t){0};
            hal_buzzer_stop();
        }

        if (!sleeping) {
            hal_display_render(FIRMWARE_VERSION, &oled_status);
        }

        // El cliente ya descontó el tiempo de OBD y de emisión. Descontar también los HAL.
        const uint32_t peripheral_ms = clock_now_ms(NULL) - step_done_ms;
        if (peripheral_ms < wait_ms) {
            clock_sleep_ms(NULL, wait_ms - peripheral_ms);
        }
    }
}

void app_main(void)
{
    init_nvs();
    uart_driver_install(CONSOLE_UART, 512, 0, 0, NULL, 0);

    device_config_load(&dev_cfg);
    power_ctrl_init();
    hal_buzzer_init();
    hal_display_init(FIRMWARE_VERSION);
    oled_status.sd_ready = hal_storage_init();
    gnss_uart_init();
    const vehicle_adapter_t adapter = init_adapter();
    oled_status.simulated = adapter.simulated;
    hal_buzzer_play_startup();

    ESP_LOGI(TAG, "DriveCore ESP-IDF iniciado (RAM libre: %lu bytes)",
             (unsigned long)esp_get_free_heap_size());
    puts("Comandos por consola: " CONSOLE_HELP);

    run_client(adapter);
}
