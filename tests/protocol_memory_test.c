// Pruebas de la memoria de protocolos aprendidos por vehículo (sin dependencia de ELM327).

#include "protocol_memory.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    protocol_memory_t memory;
    protocol_memory_init(&memory);
    assert(protocol_memory_preferred(&memory) == OBD_PROTOCOL_UNKNOWN);

    assert(protocol_memory_remember(&memory, "1D4GP00R55B123456",
                                    OBD_PROTOCOL_ISO14230_4_KWP_FAST));
    assert(!protocol_memory_remember(&memory, "1D4GP00R55B123456",
                                     OBD_PROTOCOL_ISO14230_4_KWP_FAST)); // sin cambios
    assert(protocol_memory_preferred(&memory) == OBD_PROTOCOL_ISO14230_4_KWP_FAST);

    // El más reciente va primero; un vehículo sin VIN ocupa su propia entrada.
    assert(protocol_memory_remember(&memory, "", OBD_PROTOCOL_ISO15765_4_CAN_11_500));
    assert(protocol_memory_preferred(&memory) == OBD_PROTOCOL_ISO15765_4_CAN_11_500);
    assert(protocol_memory_remember(&memory, "1D4GP00R55B123456",
                                    OBD_PROTOCOL_ISO14230_4_KWP_FAST)); // vuelve al frente
    assert(memory.count == 2 &&
           protocol_memory_preferred(&memory) == OBD_PROTOCOL_ISO14230_4_KWP_FAST);

    // Capacidad limitada: se descarta el menos reciente.
    const char *vins[] = {"AAAAAAAAAAAAAAAA1", "AAAAAAAAAAAAAAAA2", "AAAAAAAAAAAAAAAA3",
                          "AAAAAAAAAAAAAAAA4"};
    for (size_t i = 0; i < 4; ++i) {
        assert(protocol_memory_remember(&memory, vins[i], OBD_PROTOCOL_ISO9141_2));
    }
    assert(memory.count == PROTOCOL_MEMORY_SLOTS);
    assert(strcmp(memory.entries[0].vin, "AAAAAAAAAAAAAAAA4") == 0);
    for (size_t i = 0; i < memory.count; ++i) {
        assert(strcmp(memory.entries[i].vin, "1D4GP00R55B123456") != 0); // descartado
    }
    // Protocolo desconocido o VIN inválido: no se guarda.
    assert(!protocol_memory_remember(&memory, "AAAAAAAAAAAAAAAA1", OBD_PROTOCOL_UNKNOWN));
    assert(!protocol_memory_remember(&memory, "corto", OBD_PROTOCOL_ISO9141_2));
    // ISO 3779: sin I, O ni Q; solo mayúsculas.
    assert(!protocol_memory_remember(&memory, "AAAAAAAAAAAAAAAI1", OBD_PROTOCOL_ISO9141_2));
    assert(!protocol_memory_remember(&memory, "AAAAAAAAAAAAAAAO1", OBD_PROTOCOL_ISO9141_2));
    assert(!protocol_memory_remember(&memory, "aaaaaaaaaaaaaaaa1", OBD_PROTOCOL_ISO9141_2));

    // Ida y vuelta en texto (archivo de la herramienta, NVS en el ESP32).
    protocol_memory_init(&memory);
    protocol_memory_remember(&memory, "", OBD_PROTOCOL_ISO15765_4_CAN_11_500);
    protocol_memory_remember(&memory, "1D4GP00R55B123456", OBD_PROTOCOL_ISO14230_4_KWP_FAST);
    char text[256];
    int written = protocol_memory_format(&memory, text, sizeof text);
    assert(written > 0 && (size_t)written < sizeof text);
    assert(strcmp(text, "1D4GP00R55B123456 iso14230-4-kwp-fast\n- iso15765-4-can-11-500\n") == 0);
    protocol_memory_t loaded;
    assert(protocol_memory_parse(&loaded, text));
    assert(loaded.count == 2 &&
           memcmp(&loaded.entries, &memory.entries, sizeof loaded.entries[0] * 2) == 0);

    // Líneas inválidas se ignoran; texto sin ninguna válida no carga nada.
    assert(protocol_memory_parse(&loaded, "basura\nAAAAAAAAAAAAAAAA1 iso9141-2\n- desconocido\n"));
    assert(loaded.count == 1 && loaded.entries[0].protocol == OBD_PROTOCOL_ISO9141_2);
    // Un VIN repetido: vale la primera línea (la más reciente).
    assert(protocol_memory_parse(&loaded, "AAAAAAAAAAAAAAAA1 iso9141-2\n"
                                          "AAAAAAAAAAAAAAAA1 iso14230-4-kwp-fast\n- iso9141-2\n"));
    assert(loaded.count == 2 && loaded.entries[0].protocol == OBD_PROTOCOL_ISO9141_2);
    assert(!protocol_memory_parse(&loaded, "AAAAAAAAAAAAAAAI1 iso9141-2\n"));
    assert(!protocol_memory_parse(&loaded, "nada valido\n"));
    assert(loaded.count == 0);
    assert(protocol_memory_format(&memory, text, 10) > 10); // como snprintf
    puts("protocol_memory_test: OK");
    return 0;
}
