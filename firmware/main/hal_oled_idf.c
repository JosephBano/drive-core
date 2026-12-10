#include "hal_oled_idf.h"

#include "driver/i2c_master.h"
#include "esp_log.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define OLED_SDA_GPIO 21
#define OLED_SCL_GPIO 22
#define OLED_I2C_ADDR 0x3C
#define OLED_WIDTH 128
#define OLED_HEIGHT 64
#define OLED_PAGES (OLED_HEIGHT / 8)
#define OLED_I2C_TIMEOUT_MS 100

static const char *TAG = "hal_oled";

static i2c_master_bus_handle_t i2c_bus = NULL;
static i2c_master_dev_handle_t oled_dev = NULL;
static bool oled_ready = false;
static bool oled_power_on = false;
static uint8_t fb[OLED_WIDTH * OLED_PAGES];

// Fuente compacta 5x7 para ASCII imprimible (0x20..0x7E).
static const uint8_t FONT_5X7[95][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, // ' '
    {0x00, 0x00, 0x5F, 0x00, 0x00}, // '!'
    {0x00, 0x07, 0x00, 0x07, 0x00}, // '"'
    {0x14, 0x7F, 0x14, 0x7F, 0x14}, // '#'
    {0x24, 0x2A, 0x7F, 0x2A, 0x12}, // '$'
    {0x23, 0x13, 0x08, 0x64, 0x62}, // '%'
    {0x36, 0x49, 0x55, 0x22, 0x50}, // '&'
    {0x00, 0x05, 0x03, 0x00, 0x00}, // '''
    {0x00, 0x1C, 0x22, 0x41, 0x00}, // '('
    {0x00, 0x41, 0x22, 0x1C, 0x00}, // ')'
    {0x14, 0x08, 0x3E, 0x08, 0x14}, // '*'
    {0x08, 0x08, 0x3E, 0x08, 0x08}, // '+'
    {0x00, 0x50, 0x30, 0x00, 0x00}, // ','
    {0x08, 0x08, 0x08, 0x08, 0x08}, // '-'
    {0x00, 0x60, 0x60, 0x00, 0x00}, // '.'
    {0x20, 0x10, 0x08, 0x04, 0x02}, // '/'
    {0x3E, 0x51, 0x49, 0x45, 0x3E}, // '0'
    {0x00, 0x42, 0x7F, 0x40, 0x00}, // '1'
    {0x42, 0x61, 0x51, 0x49, 0x46}, // '2'
    {0x21, 0x41, 0x45, 0x4B, 0x31}, // '3'
    {0x18, 0x14, 0x12, 0x7F, 0x10}, // '4'
    {0x27, 0x45, 0x45, 0x45, 0x39}, // '5'
    {0x3C, 0x4A, 0x49, 0x49, 0x30}, // '6'
    {0x01, 0x71, 0x09, 0x05, 0x03}, // '7'
    {0x36, 0x49, 0x49, 0x49, 0x36}, // '8'
    {0x06, 0x49, 0x49, 0x29, 0x1E}, // '9'
    {0x00, 0x36, 0x36, 0x00, 0x00}, // ':'
    {0x00, 0x56, 0x36, 0x00, 0x00}, // ';'
    {0x08, 0x14, 0x22, 0x41, 0x00}, // '<'
    {0x14, 0x14, 0x14, 0x14, 0x14}, // '='
    {0x00, 0x41, 0x22, 0x14, 0x08}, // '>'
    {0x02, 0x01, 0x51, 0x09, 0x06}, // '?'
    {0x32, 0x49, 0x79, 0x41, 0x3E}, // '@'
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, // 'A'
    {0x7F, 0x49, 0x49, 0x49, 0x36}, // 'B'
    {0x3E, 0x41, 0x41, 0x41, 0x22}, // 'C'
    {0x7F, 0x41, 0x41, 0x22, 0x1C}, // 'D'
    {0x7F, 0x49, 0x49, 0x49, 0x41}, // 'E'
    {0x7F, 0x09, 0x09, 0x09, 0x01}, // 'F'
    {0x3E, 0x41, 0x49, 0x49, 0x7A}, // 'G'
    {0x7F, 0x08, 0x08, 0x08, 0x7F}, // 'H'
    {0x00, 0x41, 0x7F, 0x41, 0x00}, // 'I'
    {0x20, 0x40, 0x41, 0x3F, 0x01}, // 'J'
    {0x7F, 0x08, 0x14, 0x22, 0x41}, // 'K'
    {0x7F, 0x40, 0x40, 0x40, 0x40}, // 'L'
    {0x7F, 0x02, 0x0C, 0x02, 0x7F}, // 'M'
    {0x7F, 0x04, 0x08, 0x10, 0x7F}, // 'N'
    {0x3E, 0x41, 0x41, 0x41, 0x3E}, // 'O'
    {0x7F, 0x09, 0x09, 0x09, 0x06}, // 'P'
    {0x3E, 0x41, 0x51, 0x21, 0x5E}, // 'Q'
    {0x7F, 0x09, 0x19, 0x29, 0x46}, // 'R'
    {0x46, 0x49, 0x49, 0x49, 0x31}, // 'S'
    {0x01, 0x01, 0x7F, 0x01, 0x01}, // 'T'
    {0x3F, 0x40, 0x40, 0x40, 0x3F}, // 'U'
    {0x1F, 0x20, 0x40, 0x20, 0x1F}, // 'V'
    {0x3F, 0x40, 0x38, 0x40, 0x3F}, // 'W'
    {0x63, 0x14, 0x08, 0x14, 0x63}, // 'X'
    {0x07, 0x08, 0x70, 0x08, 0x07}, // 'Y'
    {0x61, 0x51, 0x49, 0x45, 0x43}, // 'Z'
    {0x00, 0x7F, 0x41, 0x41, 0x00}, // '['
    {0x02, 0x04, 0x08, 0x10, 0x20}, // '\'
    {0x00, 0x41, 0x41, 0x7F, 0x00}, // ']'
    {0x04, 0x02, 0x01, 0x02, 0x04}, // '^'
    {0x40, 0x40, 0x40, 0x40, 0x40}, // '_'
    {0x00, 0x01, 0x02, 0x04, 0x00}, // '`'
    {0x20, 0x54, 0x54, 0x54, 0x78}, // 'a'
    {0x7F, 0x48, 0x44, 0x44, 0x38}, // 'b'
    {0x38, 0x44, 0x44, 0x44, 0x20}, // 'c'
    {0x38, 0x44, 0x44, 0x48, 0x7F}, // 'd'
    {0x38, 0x54, 0x54, 0x54, 0x18}, // 'e'
    {0x08, 0x7E, 0x09, 0x01, 0x02}, // 'f'
    {0x0C, 0x52, 0x52, 0x52, 0x3E}, // 'g'
    {0x7F, 0x08, 0x04, 0x04, 0x78}, // 'h'
    {0x00, 0x44, 0x7D, 0x40, 0x00}, // 'i'
    {0x20, 0x40, 0x44, 0x3D, 0x00}, // 'j'
    {0x7F, 0x10, 0x28, 0x44, 0x00}, // 'k'
    {0x00, 0x41, 0x7F, 0x40, 0x00}, // 'l'
    {0x7C, 0x04, 0x18, 0x04, 0x78}, // 'm'
    {0x7C, 0x08, 0x04, 0x04, 0x78}, // 'n'
    {0x38, 0x44, 0x44, 0x44, 0x38}, // 'o'
    {0x7C, 0x14, 0x14, 0x14, 0x08}, // 'p'
    {0x08, 0x14, 0x14, 0x18, 0x7C}, // 'q'
    {0x7C, 0x08, 0x04, 0x04, 0x08}, // 'r'
    {0x48, 0x54, 0x54, 0x54, 0x20}, // 's'
    {0x04, 0x3F, 0x44, 0x40, 0x20}, // 't'
    {0x3C, 0x40, 0x40, 0x20, 0x7C}, // 'u'
    {0x1C, 0x20, 0x40, 0x20, 0x1C}, // 'v'
    {0x3C, 0x40, 0x30, 0x40, 0x3C}, // 'w'
    {0x44, 0x28, 0x10, 0x28, 0x44}, // 'x'
    {0x0C, 0x50, 0x50, 0x50, 0x3C}, // 'y'
    {0x44, 0x64, 0x54, 0x4C, 0x44}, // 'z'
    {0x00, 0x08, 0x36, 0x41, 0x00}, // '{'
    {0x00, 0x00, 0x7F, 0x00, 0x00}, // '|'
    {0x00, 0x41, 0x36, 0x08, 0x00}, // '}'
    {0x08, 0x04, 0x08, 0x10, 0x08}, // '~'
};

static esp_err_t send_cmd(uint8_t cmd)
{
    uint8_t buf[2] = {0x00, cmd};
    return i2c_master_transmit(oled_dev, buf, sizeof buf, OLED_I2C_TIMEOUT_MS);
}

static esp_err_t send_cmds(const uint8_t *cmds, size_t len)
{
    uint8_t buf[32];
    if (len + 1 > sizeof buf) {
        return ESP_ERR_INVALID_SIZE;
    }
    buf[0] = 0x00;
    memcpy(buf + 1, cmds, len);
    return i2c_master_transmit(oled_dev, buf, len + 1, OLED_I2C_TIMEOUT_MS);
}

static void flush_fb(void)
{
    if (!oled_ready || !oled_power_on) {
        return;
    }
    static const uint8_t addr_cmds[] = {0x21, 0, OLED_WIDTH - 1, 0x22, 0, OLED_PAGES - 1};
    if (send_cmds(addr_cmds, sizeof addr_cmds) != ESP_OK) {
        return;
    }
    uint8_t packet[1 + OLED_WIDTH];
    packet[0] = 0x40;
    for (int page = 0; page < OLED_PAGES; ++page) {
        memcpy(packet + 1, &fb[page * OLED_WIDTH], OLED_WIDTH);
        if (i2c_master_transmit(oled_dev, packet, sizeof packet, OLED_I2C_TIMEOUT_MS) != ESP_OK) {
            return;
        }
    }
}

static void draw_text_page(int page, int x, const char *text, bool invert)
{
    if (page < 0 || page >= OLED_PAGES || !text) {
        return;
    }
    int col = x;
    for (const char *p = text; *p && col < OLED_WIDTH; ++p) {
        uint8_t ch = (uint8_t)*p;
        const uint8_t *glyph = (ch >= 0x20 && ch <= 0x7E) ? FONT_5X7[ch - 0x20] : FONT_5X7['?' - 0x20];
        for (int i = 0; i < 5 && col < OLED_WIDTH; ++i, ++col) {
            fb[page * OLED_WIDTH + col] = invert ? (uint8_t)~glyph[i] : glyph[i];
        }
        if (col < OLED_WIDTH) {
            fb[page * OLED_WIDTH + col] = invert ? 0xFF : 0x00;
            ++col;
        }
    }
}

static void fill_page(int page, uint8_t value)
{
    if (page >= 0 && page < OLED_PAGES) {
        memset(&fb[page * OLED_WIDTH], value, OLED_WIDTH);
    }
}

bool hal_oled_init(const char *firmware_version)
{
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = OLED_SDA_GPIO,
        .scl_io_num = OLED_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags = {.enable_internal_pullup = true},
    };
    if (i2c_new_master_bus(&bus_cfg, &i2c_bus) != ESP_OK) {
        ESP_LOGW(TAG, "No se pudo inicializar el bus I2C");
        return false;
    }
    if (i2c_master_probe(i2c_bus, OLED_I2C_ADDR, OLED_I2C_TIMEOUT_MS) != ESP_OK) {
        ESP_LOGW(TAG, "OLED 0x%02X no detectada en GPIO %d/%d", OLED_I2C_ADDR, OLED_SDA_GPIO,
                 OLED_SCL_GPIO);
        return false;
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = OLED_I2C_ADDR,
        .scl_speed_hz = 400000,
    };
    if (i2c_master_bus_add_device(i2c_bus, &dev_cfg, &oled_dev) != ESP_OK) {
        return false;
    }

    static const uint8_t init_seq[] = {
        0xAE,       // Display OFF
        0xD5, 0x80, // Clock divide
        0xA8, 0x3F, // Multiplex 64
        0xD3, 0x00, // Display offset 0
        0x40,       // Start line 0
        0x8D, 0x14, // Charge pump ON
        0x20, 0x00, // Horizontal addressing mode
        0xA1,       // Segment remap
        0xC8,       // COM scan descending
        0xDA, 0x12, // COM pins
        0x81, 0xCF, // Contrast
        0xD9, 0xF1, // Pre-charge
        0xDB, 0x40, // VCOMH
        0xA4,       // Resume to RAM
        0xA6,       // Normal display
        0xAF,       // Display ON
    };
    if (send_cmds(init_seq, sizeof init_seq) != ESP_OK) {
        return false;
    }

    oled_ready = true;
    oled_power_on = true;

    memset(fb, 0, sizeof fb);
    char header[24];
    snprintf(header, sizeof header, "DriveCore %s", firmware_version ? firmware_version : "");
    draw_text_page(2, 0, header, false);
    draw_text_page(4, 0, "Iniciando sistema...", false);
    flush_fb();
    ESP_LOGI(TAG, "OLED SSD1306 lista en 0x%02X", OLED_I2C_ADDR);
    return true;
}

void hal_oled_set_power(bool on)
{
    if (!oled_ready || oled_power_on == on) {
        return;
    }
    if (send_cmd(on ? 0xAF : 0xAE) == ESP_OK) {
        oled_power_on = on;
    }
}

bool hal_oled_is_ready(void)
{
    return oled_ready;
}

void hal_oled_render(const char *firmware_version, const hal_oled_status_t *status)
{
    if (!oled_ready || !status || !oled_power_on) {
        return;
    }
    memset(fb, 0, sizeof fb);

    char line[28];
    snprintf(line, sizeof line, "DriveCore %-6.6s %s",
             firmware_version ? firmware_version : "",
             status->simulated ? "SIM" : (status->bt_connected ? "BT " : "---"));
    draw_text_page(0, 0, line, false);
    fill_page(1, 0x01);

    char pulse = status->obd_pulse ? '*' : ' ';
    const char *proto = status->protocol_label ? status->protocol_label : "?";
    if (status->sleeping) {
        draw_text_page(2, 0, "OBD : REPOSO   ATRV", false);
    } else if (status->engine_off_suspected) {
        snprintf(line, sizeof line, "OBD : APAGADO? %c %.4s", pulse, proto);
        draw_text_page(2, 0, line, false);
    } else {
        snprintf(line, sizeof line, "OBD : %s %c %.4s",
                 status->obd_reading ? "LEYENDO" : "ESPERA ", pulse, proto);
        draw_text_page(2, 0, line, false);
    }

    snprintf(line, sizeof line, "LINK: %s",
             status->simulated ? "SIMULADO" : (status->bt_connected ? "BT SPP OK" : "BUSCANDO BT"));
    draw_text_page(4, 0, line, false);

    if (status->alert.active) {
        bool inv = !status->audio_muted;
        if (inv) {
            fill_page(6, 0xFF);
            fill_page(7, 0xFF);
        }
        draw_text_page(6, 0, "! REVISAR URGENTE !", inv);
        snprintf(line, sizeof line, "%-11.11s %s", status->alert.reason,
                 status->audio_muted ? "MUTE" : "SND:ON");
        draw_text_page(7, 0, line, inv);
    } else {
        draw_text_page(7, 0,
                       status->audio_muted ? "AVISO: OK   [MUTE]" : "AVISO: SIN ALERTAS",
                       false);
    }

    flush_fb();
}
