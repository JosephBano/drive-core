#include "elm327_fake.h"

#include <stdio.h>
#include <string.h>

void elm327_fake_init(elm327_fake_t *fake)
{
    memset(fake, 0, sizeof *fake);
    fake->adapter_on = true;
    fake->ecu_on = true;
    fake->rpm = 800.0;
    fake->speed_kmh = 0.0;
    fake->coolant_c = 90.0;
    fake->voltage_v = 13.8;
    fake->has_voltage = true;
    fake->masks[0] = "4100BE3EB811";
    fake->masks[1] = "4120C0000000";
}

static bool reply(char *response, size_t capacity, const char *text)
{
    int written = snprintf(response, capacity, "%s\r\r>", text);
    return written >= 0 && (size_t)written < capacity;
}

// Respuesta OBD: cada línea de text, con cabecera y suma de KWP2000 (ECU 11).
static bool reply_obd(const elm327_fake_t *fake, char *response, size_t capacity,
                      const char *text)
{
    if (!fake->headers) {
        return reply(response, capacity, text);
    }
    char framed[256];
    size_t pos = 0;
    for (const char *line = text; *line != '\0';) {
        size_t digits = strcspn(line, "\r");
        unsigned length = (unsigned)digits / 2;
        unsigned sum = (0x80u | length) + 0xF1 + 0x11;
        for (size_t i = 0; i < digits; i += 2) {
            unsigned byte;
            sscanf(line + i, "%2x", &byte);
            sum += byte;
        }
        pos += (size_t)snprintf(framed + pos, sizeof framed - pos, "%s%02XF111%.*s%02X",
                                pos > 0 ? "\r" : "", 0x80u | length, (int)digits, line,
                                sum & 0xFF);
        line += digits + strspn(line + digits, "\r");
    }
    return reply(response, capacity, framed);
}

// Respuesta de 09 02 en KWP: cinco mensajes, el primero con un solo carácter del VIN.
static bool reply_vin(const elm327_fake_t *fake, char *response, size_t capacity)
{
    const char *vin = ELM327_FAKE_VIN;
    char text[160];
    size_t pos = (size_t)snprintf(text, sizeof text, "490201000000%02X", (unsigned)vin[0]);
    for (unsigned frame = 2; frame <= 5; ++frame) {
        pos += (size_t)snprintf(text + pos, sizeof text - pos, "\r4902%02X", frame);
        for (unsigned i = 0; i < 4; ++i) {
            pos += (size_t)snprintf(text + pos, sizeof text - pos, "%02X",
                                    (unsigned)vin[1 + (frame - 2) * 4 + i]);
        }
    }
    return reply_obd(fake, response, capacity, text);
}

bool elm327_fake_reply(elm327_fake_t *fake, const char *command, char *response,
                       size_t capacity)
{
    size_t length = strlen(command);
    if (length < 2 || command[0] == '\r' || command[length - 1] != '\r') {
        fake->bare_cr_seen = true;
        return false;
    }
    if (!fake->adapter_on) {
        return false;
    }
    char cmd[32];
    snprintf(cmd, sizeof cmd, "%.*s", (int)(length - 1), command);

    const bool fails = fake->fail_cmd && fake->fail_times > 0 && strcmp(cmd, fake->fail_cmd) == 0;
    if (fails) {
        --fake->fail_times;
    }
    if (fails && !fake->fail_with_bus_error) {
        fake->headers = false; // lo desconectaron: vuelve con los ajustes de fábrica
        return false;
    }
    if (strcmp(cmd, "ATZ") == 0) {
        fake->headers = false;
        ++fake->resets;
        return reply(response, capacity, "\r\rELM327 v1.5");
    }
    if (strcmp(cmd, "ATI") == 0) {
        return reply(response, capacity, fake->name ? fake->name : "ELM327 v1.5");
    }
    if (strcmp(cmd, "ATRV") == 0) {
        ++fake->voltage_reads;
        if (!fake->has_voltage) {
            return reply(response, capacity, "?");
        }
        char text[16];
        snprintf(text, sizeof text, "%.1fV", fake->voltage_v);
        return reply(response, capacity, text);
    }
    if (strcmp(cmd, "ATDPN") == 0) {
        return reply(response, capacity, "A5");
    }
    if (strcmp(cmd, "ATH1") == 0) {
        fake->headers = true;
    }
    if (strncmp(cmd, "AT", 2) == 0) {
        return reply(response, capacity, "OK");
    }

    ++fake->bus_requests;
    unsigned pid;
    if (strlen(cmd) == 4 && sscanf(cmd, "01%2x", &pid) == 1) {
        ++fake->pid_requests[pid];
    }
    if (fake->bus_error || fails) {
        return reply(response, capacity, "BUS ERROR");
    }
    if (!fake->ecu_on) {
        return reply(response, capacity, "NO DATA");
    }
    char text[32];
    const char *mask = strcmp(cmd, "0100") == 0   ? fake->masks[0]
                       : strcmp(cmd, "0120") == 0 ? fake->masks[1]
                                                  : NULL;
    if (mask) {
        return reply_obd(fake, response, capacity, mask);
    }
    // Aveo 2014 en ralentí (docs/bitacora/2026-12-10-aveo-pids.md).
    static const char *const aveo[][2] = {
        {"0101", "41010007E100"}, {"0104", "41040B"}, {"0106", "410680"}, {"0107", "410777"},
        {"010B", "410B1C"}, {"010E", "410E85"}, {"010F", "410F5F"}, {"0111", "411100"},
    };
    for (size_t i = 0; i < sizeof aveo / sizeof aveo[0]; ++i) {
        if (strcmp(cmd, aveo[i][0]) == 0) {
            return reply_obd(fake, response, capacity, aveo[i][1]);
        }
    }
    if (strcmp(cmd, "010C") == 0) {
        snprintf(text, sizeof text, "410C%04X", (unsigned)(fake->rpm * 4.0));
    } else if (strcmp(cmd, "010D") == 0) {
        snprintf(text, sizeof text, "410D%02X", (unsigned)fake->speed_kmh);
    } else if (strcmp(cmd, "0105") == 0) {
        snprintf(text, sizeof text, "4105%02X", (unsigned)(fake->coolant_c + 40.0));
    } else if (strcmp(cmd, "0902") == 0) {
        return reply_vin(fake, response, capacity);
    } else if (strcmp(cmd, "03") == 0) {
        snprintf(text, sizeof text, "43000000000000");
    } else if (strcmp(cmd, "07") == 0) {
        snprintf(text, sizeof text, "47000000000000");
    } else if (strcmp(cmd, "0A") == 0) {
        snprintf(text, sizeof text, "4A000000000000");
    } else {
        return reply(response, capacity, "NO DATA");
    }
    return reply_obd(fake, response, capacity, text);
}
