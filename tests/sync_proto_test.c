#include "dtc_monitor.h"
#include "sync_proto.h"

#include <assert.h>
#include <string.h>

int main(void)
{
    // 1. Serialización de GET /api/v1/status con DTCs activos
    const char dtcs[][6] = {"P0118", "P0300"};
    sync_device_status_t status = {
        .device_id = "drivecore-esp32-01",
        .firmware_version = "v1.0",
        .sd_ok = true,
        .obd_reading = true,
        .gnss_fix = true,
        .audio_muted = false,
        .pending_trips = 2,
        .active_dtcs = dtcs,
        .active_dtc_count = 2
    };
    char buf[320];
    int len = sync_format_status_json(&status, buf, sizeof buf);
    assert(len > 0);
    assert(strstr(buf, "\"protocol_version\":1") != NULL);
    assert(strstr(buf, "\"device_id\":\"drivecore-esp32-01\"") != NULL);
    assert(strstr(buf, "\"active_dtcs\":[\"P0118\",\"P0300\"]") != NULL);
    assert(strstr(buf, "\"pending_trips\":2") != NULL);
    // vin y protocol son opcionales: sin ellos no aparecen.
    assert(strstr(buf, "\"vin\"") == NULL && strstr(buf, "\"protocol\"") == NULL);

    // 1b. Con vehículo identificado.
    status.vin = "1D4GP00R55B123456";
    status.protocol = "iso14230-4-kwp-fast";
    len = sync_format_status_json(&status, buf, sizeof buf);
    assert(len > 0 && (size_t)len == strlen(buf));
    assert(strstr(buf, "\"active_dtcs\":[\"P0118\",\"P0300\"],"
                       "\"vin\":\"1D4GP00R55B123456\",\"protocol\":\"iso14230-4-kwp-fast\"}") != NULL);

    // Solo protocolo (vehículo sin servicio 09).
    status.vin = NULL;
    assert(sync_format_status_json(&status, buf, sizeof buf) > 0);
    assert(strstr(buf, "\"vin\"") == NULL);
    assert(strstr(buf, "],\"protocol\":\"iso14230-4-kwp-fast\"}") != NULL);

    // Un VIN o protocolo que rompería el contrato no se serializa.
    status.vin = "1D4GP00R55B12345";
    assert(sync_format_status_json(&status, buf, sizeof buf) == -1);
    status.vin = "1D4GP00R55B12345O";
    assert(sync_format_status_json(&status, buf, sizeof buf) == -1);
    status.vin = NULL;
    status.protocol = "KWP \"fast\"";
    assert(sync_format_status_json(&status, buf, sizeof buf) == -1);
    status.protocol = NULL;

    // 1c. PIDs soportados: en hex y en orden, sin los que solo anuncian otro bloque (20, 40...).
    obd_pid_set_t pids = {{0}};
    const uint8_t supported[] = {0x01, 0x0C, 0x20, 0x21, 0xA6};
    for (size_t i = 0; i < sizeof supported; ++i) {
        obd_pid_set_add(&pids, supported[i]);
    }
    status.supported_pids = &pids;
    assert(sync_format_status_json(&status, buf, sizeof buf) > 0);
    assert(strstr(buf, "],\"supported_pids\":[\"01\",\"0C\",\"21\",\"A6\"]}") != NULL);
    // El peor caso cabe en SYNC_STATUS_JSON_MAX; si no cabe, error.
    static char large[SYNC_STATUS_JSON_MAX];
    sync_device_status_t worst = status;
    static char many[DTC_MONITOR_MAX_CODES][6];
    for (size_t i = 0; i < DTC_MONITOR_MAX_CODES; ++i) {
        memcpy(many[i], "P0300", 6);
    }
    worst.device_id = "un-identificador-de-treinta-y-dos";
    worst.firmware_version = "una-version-de-treinta-y-dos-car.";
    worst.vin = "1D4GP00R55B123456";
    worst.protocol = "iso14230-4-kwp-fast-aaaaaaaaaaaa";
    worst.pending_trips = 4294967295u;
    worst.sd_ok = worst.obd_reading = worst.gnss_fix = worst.audio_muted = false;
    worst.active_dtcs = (const char (*)[6])many;
    worst.active_dtc_count = DTC_MONITOR_MAX_CODES;
    memset(&pids, 0xFF, sizeof pids);
    assert(sync_format_status_json(&worst, large, sizeof large) > 0);
    memset(&pids, 0xFF, sizeof pids);
    assert(sync_format_status_json(&status, large, sizeof large) > 0);
    assert(strstr(large, "\"00\"") == NULL && strstr(large, "\"FF\"]}") != NULL);
    assert(sync_format_status_json(&status, buf, sizeof buf) == -1);
    status.supported_pids = NULL;

    // Buffer corto: error, sin JSON a medias.
    char tiny[80];
    status.vin = "1D4GP00R55B123456";
    assert(sync_format_status_json(&status, tiny, sizeof tiny) == -1);
    status.vin = NULL;

    // 2. Parseo de cursor paginado para descarga reanudable
    sync_cursor_t cursor;
    assert(sync_parse_samples_query("", &cursor));
    assert(cursor.after_sequence == -1);
    assert(cursor.limit == 100);

    assert(sync_parse_samples_query("after_sequence=150&limit=50", &cursor));
    assert(cursor.after_sequence == 150);
    assert(cursor.limit == 50);

    // Límite superior recortado a 200
    assert(sync_parse_samples_query("after_sequence=0&limit=999", &cursor));
    assert(cursor.limit == 200);

    // Parámetros inválidos rechazados
    assert(!sync_parse_samples_query("after_sequence=-5", &cursor));
    assert(!sync_parse_samples_query("limit=0", &cursor));
    assert(!sync_parse_samples_query("limit=abc", &cursor));

    // 3. Parseo y respuesta de ACK de viaje
    sync_ack_t ack;
    const char *ack_json =
        "{\"trip_id\":\"trip-0001\",\"last_sequence\":359,\"sample_count\":360}";
    assert(sync_parse_ack_json(ack_json, &ack));
    assert(strcmp(ack.trip_id, "trip-0001") == 0);
    assert(ack.last_sequence == 359);
    assert(ack.sample_count == 360);

    assert(!sync_parse_ack_json("{\"trip_id\":\"\",\"last_sequence\":1,\"sample_count\":2}", &ack));
    assert(!sync_parse_ack_json("{\"trip_id\":\"trip-1\",\"last_sequence\":1,\"sample_count\":0}", &ack));

    len = sync_format_ack_response_json(ack.trip_id, true, buf, sizeof buf);
    assert(len > 0);
    assert(strcmp(buf, "{\"accepted\":true,\"trip_id\":\"trip-0001\",\"synced\":true}") == 0);

    return 0;
}
