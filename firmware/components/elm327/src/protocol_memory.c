#include "protocol_memory.h"

#include <stdio.h>
#include <string.h>

void protocol_memory_init(protocol_memory_t *memory)
{
    if (memory) {
        memset(memory, 0, sizeof *memory);
    }
}

elm327_protocol_t protocol_memory_preferred(const protocol_memory_t *memory)
{
    return memory && memory->count > 0 ? memory->entries[0].protocol : ELM327_PROTOCOL_UNKNOWN;
}

static bool valid_vin(const char *vin)
{
    if (vin[0] == '\0') {
        return true; // vehículo sin VIN
    }
    if (strlen(vin) != OBD_VIN_LENGTH) {
        return false;
    }
    for (const char *c = vin; *c != '\0'; ++c) {
        bool digit = *c >= '0' && *c <= '9';
        bool letter = *c >= 'A' && *c <= 'Z' && *c != 'I' && *c != 'O' && *c != 'Q';
        if (!digit && !letter) {
            return false;
        }
    }
    return true;
}

bool protocol_memory_remember(protocol_memory_t *memory, const char *vin,
                              elm327_protocol_t protocol)
{
    if (!memory || !vin || !valid_vin(vin) || !elm327_protocol_id(protocol)) {
        return false;
    }

    size_t found = memory->count;
    for (size_t i = 0; i < memory->count; ++i) {
        if (strcmp(memory->entries[i].vin, vin) == 0) {
            found = i;
            break;
        }
    }
    if (found == 0 && memory->count > 0 && memory->entries[0].protocol == protocol) {
        return false; // ya es la primera y no cambió
    }

    protocol_memory_entry_t entry;
    memset(&entry, 0, sizeof entry);
    memcpy(entry.vin, vin, strlen(vin));
    entry.protocol = protocol;

    // Desplaza las anteriores y pone esta primero; si no estaba y no cabe, se pierde la última.
    size_t last = found < memory->count ? found
                  : memory->count < PROTOCOL_MEMORY_SLOTS ? memory->count++
                                                          : PROTOCOL_MEMORY_SLOTS - 1;
    memmove(&memory->entries[1], &memory->entries[0], last * sizeof entry);
    memory->entries[0] = entry;
    return true;
}

int protocol_memory_format(const protocol_memory_t *memory, char *buffer, size_t size)
{
    if (!memory || (!buffer && size > 0)) {
        return -1;
    }
    size_t pos = 0;
    for (size_t i = 0; i < memory->count; ++i) {
        const protocol_memory_entry_t *entry = &memory->entries[i];
        char *dest = buffer && pos < size ? buffer + pos : NULL;
        int written = snprintf(dest, dest ? size - pos : 0, "%s %s\n",
                               entry->vin[0] ? entry->vin : "-",
                               elm327_protocol_id(entry->protocol));
        if (written < 0) {
            return -1;
        }
        pos += (size_t)written;
    }
    if (buffer && size > 0 && memory->count == 0) {
        buffer[0] = '\0';
    }
    return (int)pos;
}

bool protocol_memory_parse(protocol_memory_t *memory, const char *text)
{
    if (!memory) {
        return false;
    }
    protocol_memory_init(memory);
    if (!text) {
        return false;
    }

    // Se leen en orden (la primera es la más reciente); se insertan al final.
    for (const char *line = text; *line != '\0' && memory->count < PROTOCOL_MEMORY_SLOTS;) {
        size_t len = strcspn(line, "\n");
        char vin[32];
        char id[32];
        char copy[80];
        if (len < sizeof copy) {
            memcpy(copy, line, len);
            copy[len] = '\0';
            char extra;
            if (sscanf(copy, "%31s %31s %c", vin, id, &extra) == 2) {
                const char *key = strcmp(vin, "-") == 0 ? "" : vin;
                elm327_protocol_t protocol = elm327_protocol_from_id(id);
                bool duplicate = false;
                for (size_t i = 0; i < memory->count; ++i) {
                    duplicate |= strcmp(memory->entries[i].vin, key) == 0;
                }
                if (protocol != ELM327_PROTOCOL_UNKNOWN && valid_vin(key) && !duplicate) {
                    protocol_memory_entry_t *entry = &memory->entries[memory->count++];
                    memcpy(entry->vin, key, strlen(key));
                    entry->protocol = protocol;
                }
            }
        }
        line += len;
        line += *line == '\n';
    }
    return memory->count > 0;
}
