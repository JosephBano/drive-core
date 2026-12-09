idf_component_register(SRCS "main.c" "alerts.c" "obd.c" "obd_policy.c" "dtc_monitor.c" "obd_limiter.c" "elm327_session.c" "protocol_memory.c" "power_monitor.c" "obd_client.c" "elm327_stream.c" "telemetry.c" "gnss.c" "elm327.c" "sync_proto.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES freertos log)
