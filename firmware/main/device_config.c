#include "device_config.h"

#include "nvs.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#define NVS_NS "drivecore"
#define KEY_MAC "elm_mac"
#define KEY_BT_SLEEP "bt_sleep"
#define KEY_TELEMETRY_VERSION "telemetry_ver"
#define KEY_TELEMETRY_BOOT "telemetry_boot"
#define KEY_CAPTURE "capture"

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    return -1;
}

bool device_config_parse_mac(const char *text, uint8_t out_mac[6])
{
    if (!text || !out_mac) {
        return false;
    }
    while (*text && isspace((unsigned char)*text)) {
        ++text;
    }
    uint8_t parsed[6];
    for (int i = 0; i < 6; ++i) {
        int hi = hex_nibble(text[0]);
        int lo = hex_nibble(text[1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        parsed[i] = (uint8_t)((hi << 4) | lo);
        text += 2;
        if (i < 5) {
            if (*text != ':' && *text != '-') {
                return false;
            }
            ++text;
        }
    }
    while (*text && isspace((unsigned char)*text)) {
        ++text;
    }
    if (*text != '\0') {
        return false;
    }
    memcpy(out_mac, parsed, sizeof parsed);
    return true;
}

void device_config_format_mac(const uint8_t mac[6], char out[18])
{
    snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

bool device_config_load(device_config_t *cfg)
{
    if (!cfg) {
        return false;
    }
    memset(cfg, 0, sizeof *cfg);
    cfg->telemetry_version = DEVICE_TELEMETRY_V2;

    nvs_handle_t handle;
    if (nvs_open(NVS_NS, NVS_READONLY, &handle) != ESP_OK) {
        return true;
    }
    size_t len = sizeof cfg->mac;
    if (nvs_get_blob(handle, KEY_MAC, cfg->mac, &len) == ESP_OK && len == sizeof cfg->mac) {
        cfg->has_mac = true;
    }
    uint8_t sleep_val = 0;
    if (nvs_get_u8(handle, KEY_BT_SLEEP, &sleep_val) == ESP_OK) {
        cfg->bt_sleep = sleep_val != 0;
    }
    uint8_t version;
    if (nvs_get_u8(handle, KEY_TELEMETRY_VERSION, &version) == ESP_OK &&
        version == DEVICE_TELEMETRY_V3) {
        cfg->telemetry_version = version;
    }
    uint8_t capture = 0;
    if (nvs_get_u8(handle, KEY_CAPTURE, &capture) == ESP_OK) {
        cfg->capture = capture != 0;
    }
    nvs_close(handle);
    return true;
}

bool device_config_save_mac(const uint8_t mac[6])
{
    nvs_handle_t handle;
    if (nvs_open(NVS_NS, NVS_READWRITE, &handle) != ESP_OK) {
        return false;
    }
    esp_err_t err = nvs_set_blob(handle, KEY_MAC, mac, 6);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err == ESP_OK;
}

bool device_config_clear_mac(void)
{
    nvs_handle_t handle;
    if (nvs_open(NVS_NS, NVS_READWRITE, &handle) != ESP_OK) {
        return false;
    }
    esp_err_t err = nvs_erase_key(handle, KEY_MAC);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK;
    }
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err == ESP_OK;
}

static bool save_u8(const char *key, uint8_t value)
{
    nvs_handle_t handle;
    if (nvs_open(NVS_NS, NVS_READWRITE, &handle) != ESP_OK) {
        return false;
    }
    esp_err_t err = nvs_set_u8(handle, key, value);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err == ESP_OK;
}

bool device_config_save_bt_sleep(bool bt_sleep)
{
    return save_u8(KEY_BT_SLEEP, bt_sleep ? 1 : 0);
}

bool device_config_save_telemetry_version(uint8_t version)
{
    return (version == DEVICE_TELEMETRY_V2 || version == DEVICE_TELEMETRY_V3) &&
           save_u8(KEY_TELEMETRY_VERSION, version);
}

bool device_config_save_capture(bool capture)
{
    return save_u8(KEY_CAPTURE, capture ? 1 : 0);
}

bool device_config_reserve_telemetry_boot(uint32_t *number)
{
    nvs_handle_t handle;
    if (!number || nvs_open(NVS_NS, NVS_READWRITE, &handle) != ESP_OK) {
        return false;
    }
    uint32_t last = 0;
    esp_err_t err = nvs_get_u32(handle, KEY_TELEMETRY_BOOT, &last);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK;
    }
    if (err == ESP_OK && last != UINT32_MAX) {
        err = nvs_set_u32(handle, KEY_TELEMETRY_BOOT, last + 1);
        if (err == ESP_OK) {
            err = nvs_commit(handle);
        }
    }
    nvs_close(handle);
    if (err != ESP_OK || last == UINT32_MAX) {
        return false;
    }
    *number = last + 1;
    return true;
}
