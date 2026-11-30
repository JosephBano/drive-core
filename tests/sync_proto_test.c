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
