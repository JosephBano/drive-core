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
}

static bool reply(char *response, size_t capacity, const char *text)
{
    int written = snprintf(response, capacity, "%s\r\r>", text);
    return written >= 0 && (size_t)written < capacity;
}

// Respuesta de 09 02 en KWP: cinco mensajes, el primero con un solo carácter del VIN.
static bool reply_vin(char *response, size_t capacity)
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
    return reply(response, capacity, text);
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

    if (strcmp(cmd, "ATZ") == 0) {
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
    if (strncmp(cmd, "AT", 2) == 0) {
        return reply(response, capacity, "OK");
    }

    ++fake->bus_requests;
    if (fake->bus_error) {
        return reply(response, capacity, "BUS ERROR");
    }
    if (!fake->ecu_on) {
        return reply(response, capacity, "NO DATA");
    }
    char text[32];
    if (strcmp(cmd, "010C") == 0) {
        snprintf(text, sizeof text, "410C%04X", (unsigned)(fake->rpm * 4.0));
    } else if (strcmp(cmd, "010D") == 0) {
        snprintf(text, sizeof text, "410D%02X", (unsigned)fake->speed_kmh);
    } else if (strcmp(cmd, "0105") == 0) {
        snprintf(text, sizeof text, "4105%02X", (unsigned)(fake->coolant_c + 40.0));
    } else if (strcmp(cmd, "0902") == 0) {
        return reply_vin(response, capacity);
    } else if (strcmp(cmd, "03") == 0) {
        snprintf(text, sizeof text, "43000000000000");
    } else if (strcmp(cmd, "07") == 0) {
        snprintf(text, sizeof text, "47000000000000");
    } else if (strcmp(cmd, "0A") == 0) {
        snprintf(text, sizeof text, "4A000000000000");
    } else {
        snprintf(text, sizeof text, "NO DATA");
    }
    return reply(response, capacity, text);
}
