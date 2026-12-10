// Pruebas de la respuesta del ELM327 con cabeceras, separada por ECU (M1.3, issue #13).

#include "elm327_reply.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t ecus[8];
static size_t ecu_count;
static uint8_t bytes[64];
static size_t length;

static elm327_status_t list(const char *raw)
{
    return elm327_reply_ecus(raw, ecus, 8, &ecu_count);
}

static elm327_status_t from(const char *raw, uint32_t ecu)
{
    return elm327_reply_from(raw, ecu, bytes, sizeof bytes, &length);
}

// raw contiene una respuesta de ecu con exactamente estos bytes.
static void check_from(const char *raw, uint32_t ecu, const char *expected, size_t expected_length)
{
    assert(from(raw, ecu) == ELM327_OK);
    assert(length == expected_length && memcmp(bytes, expected, length) == 0);
}

static void check_single(const char *raw, uint32_t ecu, const char *expected, size_t expected_length)
{
    assert(list(raw) == ELM327_OK);
    assert(ecu_count == 1 && ecus[0] == ecu);
    check_from(raw, ecu, expected, expected_length);
}

static void check_formats(void)
{
    // Aveo 2014, KWP2000 (2026-12-10).
    check_single("86F1114100BE3EB8118E\r\r>", 0x11, "\x41\x00\xBE\x3E\xB8\x11", 6);
    // Con espacios, y tras las líneas informativas de la primera solicitud.
    check_single("SEARCHING...\r86 F1 11 41 00 BE 3E B8 11 8E \r\r>", 0x11,
                 "\x41\x00\xBE\x3E\xB8\x11", 6);
    check_single("BUS INIT: ...OK\r\n83F1117F01A612\r\n>", 0x11, "\x7F\x01\xA6", 3);
    check_single("bus init: ok\r83F111410D0012\r>", 0x11, "\x41\x0D\x00", 3);
    // KWP con direccionamiento funcional en el byte de formato.
    check_single("C3F110410D0012\r>", 0x10, "\x41\x0D\x00", 3);
    // ISO 9141-2 y J1850 (VPW y PWM).
    check_single("486B104100BE3EB81160\r>", 0x10, "\x41\x00\xBE\x3E\xB8\x11", 6);
    check_single("416B10410D0033\r>", 0x10, "\x41\x0D\x00", 3);
    // CAN de 11 y 29 bits; lo que sobra tras la longitud del PCI es relleno.
    check_single("7E8064100BE3FA813\r>", 0x7E8, "\x41\x00\xBE\x3F\xA8\x13", 6);
    check_single("7E803410D34AAAAAAAA\r>", 0x7E8, "\x41\x0D\x34", 3);
    check_single("7E8 03 41 0D 34\r>", 0x7E8, "\x41\x0D\x34", 3);
    check_single("18DAF11003410D34\r>", 0x18DAF110, "\x41\x0D\x34", 3);
    check_single("7e803410d34\r>", 0x7E8, "\x41\x0D\x34", 3);
}

// 01 00 contestado por motor y transmisión.
static void check_two_ecus(void)
{
    const char *can = "7E906410098180001\r7E8064100BE3FA813\r\r>";
    assert(list(can) == ELM327_OK);
    assert(ecu_count == 2 && ecus[0] == 0x7E8 && ecus[1] == 0x7E9); // el motor primero
    check_from(can, 0x7E8, "\x41\x00\xBE\x3F\xA8\x13", 6);
    check_from(can, 0x7E9, "\x41\x00\x98\x18\x00\x01", 6);

    const char *can29 = "18DAF110064100BE3FA813\r18DAF11806410098180001\r>";
    assert(list(can29) == ELM327_OK);
    assert(ecu_count == 2 && ecus[0] == 0x18DAF110 && ecus[1] == 0x18DAF118);
    check_from(can29, 0x18DAF118, "\x41\x00\x98\x18\x00\x01", 6);

    const char *kline = "86F1114100BE3EB8118E\r86F118410080000000C6\r>";
    assert(list(kline) == ELM327_OK);
    assert(ecu_count == 2 && ecus[0] == 0x11 && ecus[1] == 0x18);
    check_from(kline, 0x18, "\x41\x00\x80\x00\x00\x00", 6);

    // Una ECU que no respondió.
    assert(from(can, 0x7EA) == ELM327_ERR_EMPTY && length == 0);

    // Más ECU de las que caben.
    uint32_t one[1];
    assert(elm327_reply_ecus(can, one, 1, &ecu_count) == ELM327_ERR_OVERFLOW);
}

static void check_iso_tp(void)
{
    // Multimarco de una ECU (VIN) y respuesta corta de otra, intercaladas.
    const char *mixed = "7E81014490201314434\r7E9037F0911\r7E82147503030523535\r"
                        "7E82242313233343536\r\r>";
    assert(list(mixed) == ELM327_OK);
    assert(ecu_count == 2 && ecus[0] == 0x7E8 && ecus[1] == 0x7E9);
    check_from(mixed, 0x7E8, "\x49\x02\x01" "1D4GP00R55B123456", 20);
    check_from(mixed, 0x7E9, "\x7F\x09\x11", 3);

    // Dos multimarco entrelazados (03 con 4 y 3 DTC); el último marco lleva relleno.
    const char *both = "7E8100A430401180300\r7E9100843030700 0701\r7E82101330171AAAAAA\r"
                       "7E9210702AAAAAAAAAA\r>";
    check_from(both, 0x7E8, "\x43\x04\x01\x18\x03\x00\x01\x33\x01\x71", 10);
    check_from(both, 0x7E9, "\x43\x03\x07\x00\x07\x01\x07\x02", 8);

    // Más de 16 marcos: la numeración vuelve a 0 después de F.
    char raw[512];
    size_t pos = (size_t)snprintf(raw, sizeof raw, "7E81074490200000000\r");
    for (unsigned frame = 1; frame <= 16; ++frame) {
        pos += (size_t)snprintf(raw + pos, sizeof raw - pos, "7E82%X%02X000000000000\r",
                                frame % 16, frame);
    }
    snprintf(raw + pos, sizeof raw - pos, ">");
    uint8_t big[128];
    assert(elm327_reply_from(raw, 0x7E8, big, sizeof big, &length) == ELM327_OK);
    assert(length == 0x74 && big[6] == 0x01 && big[13] == 0x02 && big[111] == 0x10);

    // Marco fuera de secuencia, sin el primero, incompleto, o interrumpido por otro mensaje.
    assert(from("7E8100A430401180300\r7E82201330171\r>", 0x7E8) == ELM327_ERR_FORMAT);
    assert(from("7E82101330171\r>", 0x7E8) == ELM327_ERR_FORMAT);
    assert(from("7E8100A430401180300\r>", 0x7E8) == ELM327_ERR_FORMAT);
    assert(from("7E8100A430401180300\r7E8024300\r>", 0x7E8) == ELM327_ERR_FORMAT);
    // Un marco intermedio cortado o vacío: el relleno del último ocuparía su lugar.
    assert(from("7E81011430701010102\r7E82103010401\r7E82205010601AAAAAA\r>", 0x7E8) ==
           ELM327_ERR_FORMAT);
    assert(from("7E8100A430401180300\r7E821\r7E82201330171AAAAAA\r>", 0x7E8) ==
           ELM327_ERR_FORMAT);
    // Dos mensajes completos de la misma ECU.
    assert(from("7E803410D34\r7E803410D35\r>", 0x7E8) == ELM327_ERR_FORMAT);
    // El PCI anuncia más bytes de los recibidos, o ninguno; PCI desconocido.
    assert(from("7E806410D34\r>", 0x7E8) == ELM327_ERR_FORMAT);
    assert(from("7E800410D34\r>", 0x7E8) == ELM327_ERR_FORMAT);
    assert(from("7E843410D34\r>", 0x7E8) == ELM327_ERR_FORMAT);
    // No cabe.
    assert(elm327_reply_from(mixed, 0x7E8, bytes, 19, &length) == ELM327_ERR_OVERFLOW);
    assert(elm327_reply_from(mixed, 0x7E8, bytes, 20, &length) == ELM327_OK);
    assert(elm327_reply_from("7E803410D34\r>", 0x7E8, bytes, 2, &length) == ELM327_ERR_OVERFLOW);
}

static void check_kline_messages(void)
{
    // VIN en línea K: cinco mensajes de la misma ECU, seguidos; otra ECU en medio.
    const char *vin = "87F1114902010000003135\r87F11149020244344750EF\r83F1187F091128\r"
                      "87F1114902033030523501\r87F1114902043542313202\r87F1114902053334353603\r>";
    assert(list(vin) == ELM327_OK && ecu_count == 2);
    check_from(vin, 0x11,
               "\x49\x02\x01\x00\x00\x00\x31\x49\x02\x02\x44\x34\x47\x50"
               "\x49\x02\x03\x30\x30\x52\x35\x49\x02\x04\x35\x42\x31\x32"
               "\x49\x02\x05\x33\x34\x35\x36", 35);
    check_from(vin, 0x18, "\x7F\x09\x11", 3);
    assert(elm327_reply_from(vin, 0x11, bytes, 34, &length) == ELM327_ERR_OVERFLOW);
}

// 7F xx 78: la ECU avisa que tardará; vale lo que llega después.
static void check_response_pending(void)
{
    check_from("83F1117F017800\r83F111410D0012\r>", 0x11, "\x41\x0D\x00", 3);
    check_from("7E8037F0178\r7E803410D34\r>", 0x7E8, "\x41\x0D\x34", 3);
    check_from("7E8037F0978\r7E81014490201314434\r7E82147503030523535\r"
               "7E82242313233343536\r>", 0x7E8, "\x49\x02\x01" "1D4GP00R55B123456", 20);
    check_from("7E8037F0178\r>", 0x7E8, "\x7F\x01\x78", 3); // no llegó nada más
}

static void check_errors(void)
{
    assert(list("NO DATA\r\n>") == ELM327_ERR_NO_DATA);
    assert(list("STOPPED\r\n>") == ELM327_ERR_STOPPED);
    assert(list("UNABLE TO CONNECT\r\n>") == ELM327_ERR_UNABLE_TO_CONNECT);
    assert(list("BUS INIT: ...ERROR\r\n>") == ELM327_ERR_BUS_ERROR);
    assert(list("CAN ERROR\r>") == ELM327_ERR_BUS_ERROR);
    assert(list("83F111410D0012 <DATA ERROR\r>") == ELM327_ERR_BUS_ERROR);
    assert(list("?\r\n>") == ELM327_ERR_UNKNOWN_CMD);
    assert(list("  > ") == ELM327_ERR_EMPTY);
    assert(list("BUS INIT: ...OK\r\r>") == ELM327_ERR_EMPTY);
    assert(list(NULL) == ELM327_ERR_FORMAT);

    // Sin cabeceras, identificador que no es de OBD, longitud KWP que no cuadra, destino
    // distinto del escáner, texto, demasiado corta o larga.
    const char *bad[] = {"4100BE3EB811\r>", "410D34\r>", "12303410D34\r>", "85F111410D0012\r>",
                         "83F011410D0012\r>", "18DBF11003410D34\r>", "ACT ALERT\r>", "7E8\r>",
                         "7E80\r>", "86F111\r>", "7E8064100BE3FA81300112233\r>", "7E8 03 41 0G 34\r>"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        assert(list(bad[i]) == ELM327_ERR_FORMAT && ecu_count == 0);
        assert(from(bad[i], 0x7E8) == ELM327_ERR_FORMAT);
    }
    // Una línea inválida de otra ECU invalida todo: no se informa una lectura a medias.
    assert(from("7E803410D34\r7E9\r>", 0x7E8) == ELM327_ERR_FORMAT);

    assert(elm327_reply_ecus("7E803410D34\r>", NULL, 8, &ecu_count) == ELM327_ERR_FORMAT);
    assert(elm327_reply_from("7E803410D34\r>", 0x7E8, NULL, 8, &length) == ELM327_ERR_FORMAT);
}

int main(void)
{
    check_formats();
    check_two_ecus();
    check_iso_tp();
    check_kline_messages();
    check_response_pending();
    check_errors();
    return 0;
}
