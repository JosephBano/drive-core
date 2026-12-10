#include "bt_spp_stream.h"

#include "esp_bt.h"
#include "esp_bt_device.h"
#include "esp_bt_main.h"
#include "esp_gap_bt_api.h"
#include "esp_log.h"
#include "esp_spp_api.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/stream_buffer.h"

#include <string.h>

#define SPP_RX_BUFFER_BYTES 1024
#define SPP_CONNECT_TIMEOUT_MS 15000

#define EVT_INIT_DONE BIT0
#define EVT_CONNECTED BIT1
#define EVT_FAILED BIT2

static const char *TAG = "bt_spp";

static esp_bd_addr_t target_bda;
static EventGroupHandle_t spp_events = NULL;
static StreamBufferHandle_t rx_stream = NULL;
static volatile uint32_t spp_handle = 0;
static bool bt_initialized = false;

static void gap_callback(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *param)
{
    switch (event) {
    case ESP_BT_GAP_PIN_REQ_EVT: {
        // PIN estándar de adaptadores ELM327 / V-LINK (1234).
        esp_bt_pin_code_t pin = {'1', '2', '3', '4'};
        ESP_LOGI(TAG, "Respondiendo PIN heredado 1234");
        esp_bt_gap_pin_reply(param->pin_req.bda, true, 4, pin);
        break;
    }
    case ESP_BT_GAP_CFM_REQ_EVT:
        ESP_LOGI(TAG, "Confirmando emparejamiento SSP");
        esp_bt_gap_ssp_confirm_reply(param->cfm_req.bda, true);
        break;
    case ESP_BT_GAP_AUTH_CMPL_EVT:
        if (param->auth_cmpl.stat == ESP_BT_STATUS_SUCCESS) {
            ESP_LOGI(TAG, "Autenticación Bluetooth completada (%s)",
                     param->auth_cmpl.device_name);
        } else {
            ESP_LOGW(TAG, "Autenticación Bluetooth fallida (estado=%d)", param->auth_cmpl.stat);
        }
        break;
    default:
        break;
    }
}

static void spp_callback(esp_spp_cb_event_t event, esp_spp_cb_param_t *param)
{
    switch (event) {
    case ESP_SPP_INIT_EVT:
        if (param->init.status == ESP_SPP_SUCCESS) {
            xEventGroupSetBits(spp_events, EVT_INIT_DONE);
        }
        break;
    case ESP_SPP_DISCOVERY_COMP_EVT:
        if (param->disc_comp.status == ESP_SPP_SUCCESS && param->disc_comp.scn_num > 0) {
            ESP_LOGI(TAG, "Canal SPP encontrado: SCN=%u; conectando...",
                     (unsigned)param->disc_comp.scn[0]);
            esp_err_t err = esp_spp_connect(ESP_SPP_SEC_AUTHENTICATE, ESP_SPP_ROLE_MASTER,
                                            param->disc_comp.scn[0], target_bda);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "esp_spp_connect falló: %s", esp_err_to_name(err));
                xEventGroupSetBits(spp_events, EVT_FAILED);
            }
        } else {
            ESP_LOGW(TAG, "Servicio SPP no encontrado (estado=%d, canales=%u)",
                     param->disc_comp.status, (unsigned)param->disc_comp.scn_num);
            xEventGroupSetBits(spp_events, EVT_FAILED);
        }
        break;
    case ESP_SPP_OPEN_EVT:
        if (param->open.status == ESP_SPP_SUCCESS) {
            spp_handle = param->open.handle;
            ESP_LOGI(TAG, "Conectado por Bluetooth SPP (handle=%lu)", (unsigned long)spp_handle);
            xEventGroupSetBits(spp_events, EVT_CONNECTED);
        } else {
            spp_handle = 0;
            ESP_LOGW(TAG, "Apertura SPP fallida (estado=%d)", param->open.status);
            xEventGroupSetBits(spp_events, EVT_FAILED);
        }
        break;
    case ESP_SPP_DATA_IND_EVT:
        if (rx_stream && param->data_ind.len > 0) {
            xStreamBufferSend(rx_stream, param->data_ind.data, param->data_ind.len, 0);
        }
        break;
    case ESP_SPP_CLOSE_EVT:
        ESP_LOGW(TAG, "Enlace Bluetooth SPP cerrado");
        spp_handle = 0;
        xEventGroupClearBits(spp_events, EVT_CONNECTED);
        xEventGroupSetBits(spp_events, EVT_FAILED);
        break;
    default:
        break;
    }
}

bool bt_spp_stream_init(const uint8_t remote_mac[6])
{
    if (!remote_mac) {
        return false;
    }
    memcpy(target_bda, remote_mac, sizeof target_bda);
    if (bt_initialized) {
        return true;
    }

    spp_events = xEventGroupCreate();
    rx_stream = xStreamBufferCreate(SPP_RX_BUFFER_BYTES, 1);
    if (!spp_events || !rx_stream) {
        return false;
    }

    esp_err_t err = esp_bt_controller_mem_release(ESP_BT_MODE_BLE);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "mem_release BLE: %s", esp_err_to_name(err));
    }

    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    if (esp_bt_controller_init(&bt_cfg) != ESP_OK ||
        esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT) != ESP_OK) {
        ESP_LOGE(TAG, "Error iniciando controlador BT Clásico");
        return false;
    }

    esp_bluedroid_config_t bluedroid_cfg = BT_BLUEDROID_INIT_CONFIG_DEFAULT();
    if (esp_bluedroid_init_with_cfg(&bluedroid_cfg) != ESP_OK ||
        esp_bluedroid_enable() != ESP_OK) {
        ESP_LOGE(TAG, "Error iniciando Bluedroid");
        return false;
    }

    if (esp_bt_gap_register_callback(gap_callback) != ESP_OK ||
        esp_spp_register_callback(spp_callback) != ESP_OK) {
        return false;
    }

    esp_bt_io_cap_t iocap = ESP_BT_IO_CAP_NONE;
    esp_bt_gap_set_security_param(ESP_BT_SP_IOCAP_MODE, &iocap, sizeof iocap);
    esp_bt_gap_set_device_name("DriveCore");

    esp_spp_cfg_t spp_cfg = {
        .mode = ESP_SPP_MODE_CB,
        .enable_l2cap_ertm = true,
        .tx_buffer_size = 0,
    };
    if (esp_spp_enhanced_init(&spp_cfg) != ESP_OK) {
        ESP_LOGE(TAG, "Error iniciando SPP");
        return false;
    }

    EventBits_t bits = xEventGroupWaitBits(spp_events, EVT_INIT_DONE, pdFALSE, pdTRUE,
                                           pdMS_TO_TICKS(5000));
    if ((bits & EVT_INIT_DONE) == 0) {
        ESP_LOGE(TAG, "Tiempo agotado esperando inicialización SPP");
        return false;
    }

    bt_initialized = true;
    return true;
}

static bool spp_connect(void *context)
{
    (void)context;
    if (!bt_initialized) {
        return false;
    }
    if (spp_handle != 0) {
        return true;
    }
    xStreamBufferReset(rx_stream);
    xEventGroupClearBits(spp_events, EVT_CONNECTED | EVT_FAILED);

    esp_err_t err = esp_spp_start_discovery(target_bda);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_spp_start_discovery falló: %s", esp_err_to_name(err));
        return false;
    }

    EventBits_t bits = xEventGroupWaitBits(spp_events, EVT_CONNECTED | EVT_FAILED, pdTRUE,
                                           pdFALSE, pdMS_TO_TICKS(SPP_CONNECT_TIMEOUT_MS));
    return (bits & EVT_CONNECTED) != 0 && spp_handle != 0;
}

static bool spp_write(void *context, const uint8_t *data, size_t length)
{
    (void)context;
    uint32_t handle = spp_handle;
    if (handle == 0 || !data || length == 0) {
        return false;
    }
    return esp_spp_write(handle, (int)length, (uint8_t *)data) == ESP_OK;
}

static int spp_read(void *context, uint32_t timeout_ms)
{
    (void)context;
    uint8_t byte = 0;
    if (xStreamBufferReceive(rx_stream, &byte, 1, 0) == 1) {
        return (int)byte;
    }
    if (spp_handle == 0) {
        return ELM327_STREAM_LOST;
    }
    if (timeout_ms == 0) {
        return ELM327_STREAM_TIMEOUT;
    }

    int64_t deadline_us = esp_timer_get_time() + ((int64_t)timeout_ms * 1000LL);
    for (;;) {
        int64_t remaining_us = deadline_us - esp_timer_get_time();
        if (remaining_us <= 0) {
            return ELM327_STREAM_TIMEOUT;
        }
        uint32_t slice_ms = (uint32_t)(remaining_us / 1000LL);
        if (slice_ms > 50) {
            slice_ms = 50;
        }
        if (slice_ms == 0) {
            slice_ms = 1;
        }
        if (xStreamBufferReceive(rx_stream, &byte, 1, pdMS_TO_TICKS(slice_ms)) == 1) {
            return (int)byte;
        }
        if (spp_handle == 0) {
            return ELM327_STREAM_LOST;
        }
    }
}

static uint32_t spp_now_ms(void *context)
{
    (void)context;
    return (uint32_t)(esp_timer_get_time() / 1000LL);
}

elm327_stream_t bt_spp_stream_interface(void)
{
    elm327_stream_t stream = {
        .connect = spp_connect,
        .write = spp_write,
        .read = spp_read,
        .now_ms = spp_now_ms,
        .context = NULL,
    };
    return stream;
}

void bt_spp_stream_disconnect(void)
{
    uint32_t handle = spp_handle;
    if (handle != 0) {
        esp_spp_disconnect(handle);
        spp_handle = 0;
    }
}

bool bt_spp_stream_is_connected(void)
{
    return spp_handle != 0;
}
