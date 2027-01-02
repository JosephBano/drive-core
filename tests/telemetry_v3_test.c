#include "telemetry_v3.h"

#include <assert.h>
#include <math.h>
#include <string.h>

static void check_session(void)
{
    char line[TELEMETRY_V3_JSON_MAX];
    obd_pid_set_t pids = {0};
    obd_pid_set_add(&pids, 0x00);
    obd_pid_set_add(&pids, 0x0C);
    obd_pid_set_add(&pids, 0x20);
    telemetry_session_t session = {
        .trip_id = "trip-0001", .device_id = "drive\"core", .firmware = "host\\test",
        .vin = "KL1TD5DE0EB000000", .protocol = OBD_PROTOCOL_ISO14230_4_KWP_FAST,
        .supported_pids = &pids,
    };
    int length = telemetry_format_session_json(&session, line, sizeof line);
    assert(length > 0 && (size_t)length == strlen(line));
    assert(length == telemetry_format_session_json(&session, NULL, 0));
    const char *escaped_device = strstr(line, "\"device_id\":\"drive\\\"core\"");
    assert(escaped_device);
    assert(strstr(line, "\"firmware\":\"host\\\\test\""));
    assert(strstr(line, "\"protocol\":\"iso14230-4-kwp-fast\""));
    assert(strstr(line, "\"vin\":\"KL1TD5DE0EB000000\""));
    assert(strstr(line, "\"supported_pids\":[\"01:0C\"]"));

    char prefix[TELEMETRY_V3_JSON_MAX];
    const size_t end_of_escape = (size_t)(strchr(escaped_device, '\\') - line) + 2;
    memset(prefix, 'X', sizeof prefix);
    assert(telemetry_format_session_json(&session, prefix, end_of_escape) == length);
    assert(memcmp(prefix, line, end_of_escape - 1) == 0);
    assert(prefix[end_of_escape - 1] == '\0' && prefix[end_of_escape] == 'X');

    memset(&pids, 0, sizeof pids);
    session.vin = NULL;
    session.protocol = OBD_PROTOCOL_UNKNOWN;
    assert(telemetry_format_session_json(&session, line, sizeof line) > 0);
    assert(strstr(line, "\"vehicle\":{}"));
    assert(strstr(line, "\"supported_pids\":[]"));
    session.supported_pids = NULL;
    assert(telemetry_format_session_json(&session, line, sizeof line) > 0);
    assert(!strstr(line, "supported_pids"));
    session.trip_id = "..";
    assert(telemetry_format_session_json(&session, line, sizeof line) == -1);
    session.trip_id = "trip-0002";
    session.supported_pids = &pids;
    memset(&pids, 0xff, sizeof pids);
    length = telemetry_format_session_json(&session, line, sizeof line);
    assert(length > 1984 && (size_t)length < sizeof line);
    assert(strstr(line, "\"01:FF\"]"));
    session.j1979_2 = true;
    length = telemetry_format_session_json(&session, line, sizeof line);
    assert(length > 2480 && (size_t)length < sizeof line);
    assert(strstr(line, "[\"22:F401\",") && strstr(line, "\"22:F4FF\"]"));
    session.firmware = "build\r\nother line";
    assert(telemetry_format_session_json(&session, NULL, 0) == -1);
}

static void check_sample(void)
{
    telemetry_sample_t sample = {.sequence = 42, .has_battery_v = true, .battery_v = 13.5};
    telemetry_values_t values = {0};
    values.present[OBD_PARAM_ENGINE_RPM] = true;
    values.values[OBD_PARAM_ENGINE_RPM] = 812.25;
    values.values[OBD_PARAM_ENGINE_COOLANT_TEMP] = 88;
    values.present[OBD_PARAM_VEHICLE_SPEED] = true;
    values.values[OBD_PARAM_VEHICLE_SPEED] = NAN;
    values.present[OBD_PARAM_OBD_MONITOR_STATUS_MIL] = true;
    values.values[OBD_PARAM_OBD_MONITOR_STATUS_MIL] = 1;
    dtc_monitor_t dtc = {.stored = {.count = 1, .codes = {"P0118"}},
                         .pending = {.count = 2, .codes = {"P0118", "U0100"}},
                         .permanent = {.count = 1, .codes = {"P0133"}}};
    char line[TELEMETRY_V3_JSON_MAX];
    int length = telemetry_format_json_v3(&sample, &values, "j1979", UINT64_C(4294967300),
                                         NULL, &dtc, line, sizeof line);
    assert(length > 0 && (size_t)length == strlen(line));
    assert(strstr(line, "\"uptime_ms\":4294967300"));
    assert(strstr(line, "\"engine.rpm\":{\"v\":812.25,\"src\":\"j1979\"}"));
    assert(strstr(line, "\"vehicle.battery_voltage\":{\"v\":13.5,\"src\":\"adapter\"}"));
    assert(strstr(line, "\"obd.monitor_status.mil\":{\"v\":1,\"src\":\"j1979\"}"));
    assert(!strstr(line, "coolant") && !strstr(line, "vehicle.speed") && !strstr(line, "null"));
    assert(strstr(line, "\"dtcs\":[\"P0118\",\"U0100\",\"P0133\"]"));
    assert(telemetry_format_json_v3(&sample, &values, "j1979-2", 0, NULL, NULL, line,
                                    sizeof line) > 0);
    assert(strstr(line, "\"engine.rpm\":{\"v\":812.25,\"src\":\"j1979-2\"}"));
    assert(strstr(line, "\"vehicle.battery_voltage\":{\"v\":13.5,\"src\":\"adapter\"}"));
    sample.has_battery_v = false;
    const gnss_fix_t fix = {true, 4.711, -74.0721, 1.0};
    length = telemetry_format_json_v3(&sample, NULL, "j1979", 0, &fix, NULL, line, sizeof line);
    assert(length > 0);
    assert(strstr(line, "\"params\":{}"));
    assert(strstr(line, "\"gnss\":{\"valid\":true,"));
    assert(telemetry_format_json_v3(&sample, NULL, "j1979", 0, &fix, NULL, line, 4) == length);
    assert(line[3] == '\0');
}

static size_t request(void *context, uint8_t service, const uint8_t *data, size_t data_len,
                      uint8_t *response, size_t capacity)
{
    const unsigned cycle = *(unsigned *)context;
    if (service == 1 && data_len == 1 && data[0] == 0x04) {
        const uint8_t load[] = {0x41, 0x04, 128};
        assert(capacity >= sizeof load);
        memcpy(response, load, sizeof load);
        return sizeof load;
    }
    if (cycle == 2 && service == 1 && data_len == 1 && data[0] == 0x0D) {
        return 0;
    }
    return obd_simulated_request(context, service, data, data_len, response, capacity);
}

static void check_fresh_values(void)
{
    unsigned cycle = 0;
    const obd_transport_t transport = {.request = request, .context = &cycle};
    obd_pids_t pids = {.known = true};
    obd_pid_set_add(&pids.all, 0x04);
    obd_pid_set_add(&pids.all, 0x05);
    obd_pid_set_add(&pids.all, 0x0D);
    telemetry_values_t values;
    telemetry_rotation_t rotation = {0};
    telemetry_sample_t sample;
    assert(telemetry_collect_cycle(&transport, &pids, &rotation, cycle, &sample, &values));
    assert(values.present[OBD_PARAM_ENGINE_COOLANT_TEMP]);
    assert(!values.present[OBD_PARAM_ENGINE_LOAD]);
    const double coolant = sample.coolant_c;

    ++cycle;
    assert(telemetry_collect_cycle(&transport, &pids, &rotation, cycle, &sample, &values));
    assert(values.present[OBD_PARAM_ENGINE_LOAD]);
    assert(!values.present[OBD_PARAM_ENGINE_COOLANT_TEMP]);
    assert(sample.coolant_c == coolant);

    ++cycle;
    assert(telemetry_collect_cycle(&transport, &pids, &rotation, cycle, &sample, &values));
    assert(values.present[OBD_PARAM_ENGINE_RPM]);
    assert(!values.present[OBD_PARAM_VEHICLE_SPEED]);
    assert(!telemetry_collect_rotating(&transport, &pids, &rotation, cycle, &sample));
}

static void check_trip_id(void)
{
    char id[TELEMETRY_TRIP_ID_MAX + 1];
    telemetry_format_trip_id(id, 0x112345678u, 2);
    assert(strcmp(id, "t0000000112345678-00000002") == 0);
    telemetry_format_trip_id(id, UINT64_MAX, UINT32_MAX);
    assert(telemetry_trip_id_valid(id));
}

int main(void)
{
    check_trip_id();
    check_session();
    check_sample();
    check_fresh_values();
    return 0;
}
