// Prueba de la lista de servicios permitidos (M0.1, issue #5).
//
// La tabla esperada se lee de docs/seguridad.md, de modo que el documento y la
// política no pueden divergir. Además se fija a mano la lista de servicios
// peligrosos para que una edición del documento no pueda desbloquearlos.

#include "obd_policy.h"

#include <assert.h>
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef SECURITY_DOC
#define SECURITY_DOC "docs/seguridad.md"
#endif

typedef enum { UNLISTED = 0, ALLOWED, CONDITIONAL, BLOCKED } doc_status_t;

static doc_status_t doc_table[256];

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    c = (char)toupper((unsigned char)c);
    return (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
}

// Clasifica la columna "Estado". Falla ante un estado desconocido para que
// un cambio de redacción no se interprete en silencio como permitido.
static doc_status_t classify(const char *status)
{
    while (*status == ' ' || *status == '*') {
        ++status;
    }
    if (strncmp(status, "Bloqueado", 9) == 0) {
        return BLOCKED;
    }
    if (strncmp(status, "Permitido", 9) == 0) {
        const char *rest = status + 9;
        while (*rest == ' ' || *rest == '*') {
            ++rest;
        }
        return (*rest == '|' || *rest == '\0' || *rest == '\n') ? ALLOWED : CONDITIONAL;
    }
    fprintf(stderr, "Estado desconocido en %s: %s", SECURITY_DOC, status);
    abort();
}

// Lee la tabla de "Servicios de diagnóstico permitidos": filas con la forma
// | `01` | Nombre | Estado |, donde la primera celda puede listar varios
// servicios (`2E` / `3B`).
static size_t load_doc_table(void)
{
    FILE *doc = fopen(SECURITY_DOC, "r");
    if (!doc) {
        fprintf(stderr, "No se pudo abrir %s (ejecuta desde la raíz del repo)\n", SECURITY_DOC);
        abort();
    }

    char line[512];
    bool in_section = false;
    size_t listed = 0;
    while (fgets(line, sizeof line, doc)) {
        if (strncmp(line, "## ", 3) == 0) {
            in_section = strstr(line, "Servicios de diagnóstico permitidos") != NULL;
            continue;
        }
        if (!in_section || strncmp(line, "| `", 3) != 0) {
            continue;
        }

        char *first_cell_end = strchr(line + 1, '|');
        char *second_cell_end = first_cell_end ? strchr(first_cell_end + 1, '|') : NULL;
        assert(second_cell_end != NULL);
        doc_status_t status = classify(second_cell_end + 1);

        for (char *p = line + 1; p < first_cell_end; ++p) {
            if (*p != '`') {
                continue;
            }
            int hi = hex_digit(p[1]);
            int lo = hex_digit(p[2]);
            assert(hi >= 0 && lo >= 0 && p[3] == '`');
            unsigned service = (unsigned)(hi * 16 + lo);
            assert(doc_table[service] == UNLISTED); // sin duplicados
            doc_table[service] = status;
            ++listed;
            p += 3;
        }
    }
    fclose(doc);
    return listed;
}

// Las lecturas de J1979-2 se permiten por sus datos, sin la bandera; nada más de 22 y 19.
static void check_j1979_2(void)
{
    const bool extended = DRIVECORE_OBD_EXTENDED_SERVICES;
    uint8_t data[6] = {0};
    for (unsigned first = 0; first < 256; ++first) {
        for (unsigned second = 0; second < 256; ++second) {
            data[0] = (uint8_t)first;
            data[1] = (uint8_t)second;
            for (size_t length = 0; length <= sizeof data; ++length) {
                const bool did = length == 2 && first == 0xF4;
                const bool dtc = second == 0x33 && ((length == 4 && first == 0x42) ||
                                                   (length == 2 && first == 0x55));
                assert(obd_request_allowed(0x22, data, length) == (did || extended));
                assert(obd_request_allowed(0x19, data, length) == (dtc || extended));
                // Los mismos datos no abren ningún otro servicio.
                assert(!obd_request_allowed(0x2E, data, length));
                assert(!obd_request_allowed(0x14, data, length));
                assert(!obd_request_allowed(0x31, data, length));
            }
        }
    }
    assert(obd_request_allowed(0x22, NULL, 2) == extended);
}

int main(void)
{
    size_t listed = load_doc_table();
    assert(listed >= 20); // la tabla se encontró y se leyó completa

    // Los 256 valores coinciden con el documento; lo no listado se rechaza.
    for (unsigned service = 0; service < 256; ++service) {
        bool expected = doc_table[service] == ALLOWED ||
                        (doc_table[service] == CONDITIONAL && DRIVECORE_OBD_EXTENDED_SERVICES);
        if (obd_service_allowed((uint8_t)service) != expected) {
            fprintf(stderr, "Servicio 0x%02X: política=%d, %s=%d\n", service,
                    obd_service_allowed((uint8_t)service), SECURITY_DOC, expected);
            return 1;
        }
    }

    // Lista fija del issue #5: permitidos siempre.
    static const uint8_t always_allowed[] = {0x01, 0x02, 0x03, 0x07, 0x09, 0x0A};
    for (size_t i = 0; i < sizeof always_allowed; ++i) {
        assert(doc_table[always_allowed[i]] == ALLOWED);
        assert(obd_service_allowed(always_allowed[i]));
    }

    // Lecturas ampliadas: solo con la bandera de compilación (M4).
    static const uint8_t extended[] = {0x19, 0x21, 0x22};
    for (size_t i = 0; i < sizeof extended; ++i) {
        assert(doc_table[extended[i]] == CONDITIONAL);
        assert(obd_service_allowed(extended[i]) == (bool)DRIVECORE_OBD_EXTENDED_SERVICES);
    }

    // Lista fija del issue #5: bloqueados siempre, diga lo que diga el documento.
    static const uint8_t never_allowed[] = {0x04, 0x08, 0x10, 0x11, 0x14, 0x27, 0x2E, 0x2F,
                                            0x30, 0x31, 0x34, 0x35, 0x36, 0x37, 0x3B, 0x3D};
    for (size_t i = 0; i < sizeof never_allowed; ++i) {
        assert(doc_table[never_allowed[i]] == BLOCKED);
        assert(!obd_service_allowed(never_allowed[i]));
    }

    check_j1979_2();

    // obd_policy_authorize decide igual y registra cada rechazo.
    unsigned long before = obd_policy_rejected_count();
    const uint8_t pid = 0x0C;
    assert(obd_policy_authorize(0x01, &pid, 1));
    assert(obd_policy_rejected_count() == before);
    assert(!obd_policy_authorize(0x04, NULL, 0));
    assert(!obd_policy_authorize(0x27, &pid, 1));
    assert(obd_policy_rejected_count() == before + 2);

    return 0;
}
