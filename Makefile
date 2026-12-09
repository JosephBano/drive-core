CC ?= cc
PYTHON ?= python3
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -pedantic
CORE := firmware/main
BIN := build/host
# obd.c aplica la política de servicios: todo lo que lo enlaza necesita obd_policy.
POLICY := $(CORE)/obd_policy.c $(CORE)/obd_policy.h
# Para pruebas que recorren los 256 servicios sin llenar la salida de rechazos.
QUIET_POLICY := -DDRIVECORE_OBD_POLICY_SILENT

.PHONY: test test-contracts test-mobile simulate live-rfcomm

test: $(BIN)/alerts_test $(BIN)/obd_test $(BIN)/obd_request_test $(BIN)/dtc_test $(BIN)/obd_limiter_test $(BIN)/elm327_session_test $(BIN)/power_monitor_test $(BIN)/obd_client_test $(BIN)/obd_policy_test $(BIN)/obd_policy_extended_test $(BIN)/gnss_test $(BIN)/elm327_test $(BIN)/telemetry_test $(BIN)/sync_proto_test $(BIN)/simulate
	$(BIN)/alerts_test
	$(BIN)/obd_test
	$(BIN)/obd_request_test
	$(BIN)/dtc_test
	$(BIN)/obd_limiter_test
	$(BIN)/elm327_session_test
	$(BIN)/power_monitor_test
	$(BIN)/obd_client_test
	$(BIN)/obd_policy_test
	$(BIN)/obd_policy_extended_test
	$(BIN)/gnss_test
	$(BIN)/elm327_test
	$(BIN)/telemetry_test
	$(BIN)/sync_proto_test
	$(BIN)/simulate > $(BIN)/telemetry.jsonl
	$(PYTHON) tests/check_telemetry.py $(BIN)/telemetry.jsonl
	$(BIN)/simulate --v2 > $(BIN)/telemetry-v2.jsonl
	$(PYTHON) tests/check_telemetry.py --v2 $(BIN)/telemetry-v2.jsonl

test-contracts: $(BIN)/simulate $(BIN)/simulate_status
	$(BIN)/simulate > $(BIN)/contract-telemetry.jsonl
	$(BIN)/simulate --v2 > $(BIN)/contract-telemetry-v2.jsonl
	$(BIN)/simulate_status > $(BIN)/contract-sync-status.jsonl
	$(PYTHON) tests/check_contracts.py $(BIN)/contract-telemetry.jsonl \
		$(BIN)/contract-telemetry-v2.jsonl $(BIN)/contract-sync-status.jsonl
	$(PYTHON) tools/vehicle_db.py check
	$(PYTHON) tests/check_vehicle_db.py

test-mobile:
	node --test mobile/tests/syncClient.test.mjs

# make simulate TELEMETRY_VERSION=2 emite telemetry-v2.
TELEMETRY_VERSION ?= 1
simulate: $(BIN)/simulate
	@$(BIN)/simulate $(if $(filter 2,$(TELEMETRY_VERSION)),--v2)

$(BIN)/alerts_test: tests/alerts_test.c $(CORE)/alerts.c $(CORE)/alerts.h | $(BIN)
	$(CC) $(CFLAGS) -I$(CORE) $(filter %.c,$^) -o $@

$(BIN)/obd_test: tests/obd_test.c $(CORE)/obd.c $(CORE)/obd.h $(POLICY) | $(BIN)
	$(CC) $(CFLAGS) -I$(CORE) $(filter %.c,$^) -lm -o $@

$(BIN)/obd_request_test: tests/obd_request_test.c $(CORE)/obd.c $(CORE)/obd.h $(POLICY) | $(BIN)
	$(CC) $(CFLAGS) $(QUIET_POLICY) -I$(CORE) $(filter %.c,$^) -o $@

$(BIN)/dtc_test: tests/dtc_test.c $(addprefix $(CORE)/,dtc_monitor.c dtc_monitor.h obd.c obd.h) $(POLICY) | $(BIN)
	$(CC) $(CFLAGS) -I$(CORE) $(filter %.c,$^) -o $@

$(BIN)/obd_limiter_test: tests/obd_limiter_test.c $(addprefix $(CORE)/,obd_limiter.c obd_limiter.h obd.c obd.h telemetry.c telemetry.h gnss.c gnss.h dtc_monitor.c dtc_monitor.h) $(POLICY) | $(BIN)
	$(CC) $(CFLAGS) $(QUIET_POLICY) -I$(CORE) $(filter %.c,$^) -lm -o $@

$(BIN)/elm327_session_test: tests/elm327_session_test.c $(addprefix $(CORE)/,elm327_session.c elm327_session.h protocol_memory.c protocol_memory.h elm327.c elm327.h obd.c obd.h) $(POLICY) | $(BIN)
	$(CC) $(CFLAGS) -I$(CORE) $(filter %.c,$^) -o $@

$(BIN)/power_monitor_test: tests/power_monitor_test.c $(CORE)/power_monitor.c $(CORE)/power_monitor.h | $(BIN)
	$(CC) $(CFLAGS) -I$(CORE) $(filter %.c,$^) -o $@

# Cliente OBD completo (obd_client): la herramienta RFCOMM, el puente de banco y el firmware.
CLIENT_SRCS := $(addprefix $(CORE)/,obd_client.c obd_client.h elm327.c elm327.h elm327_session.c elm327_session.h obd.c obd.h obd_limiter.c obd_limiter.h protocol_memory.c protocol_memory.h power_monitor.c power_monitor.h telemetry.c telemetry.h gnss.c gnss.h dtc_monitor.c dtc_monitor.h) $(POLICY)

$(BIN)/obd_client_test: tests/obd_client_test.c tests/elm327_fake.c tests/elm327_fake.h $(CORE)/elm327_stream.c $(CORE)/elm327_stream.h $(CLIENT_SRCS) | $(BIN)
	$(CC) $(CFLAGS) -I$(CORE) $(filter %.c,$^) -lm -o $@

# La prueba lee docs/seguridad.md: se recompila si cambia la tabla.

$(BIN)/obd_policy_test: tests/obd_policy_test.c $(POLICY) docs/seguridad.md | $(BIN)
	$(CC) $(CFLAGS) -I$(CORE) $(filter %.c,$^) -o $@

$(BIN)/obd_policy_extended_test: tests/obd_policy_test.c $(POLICY) docs/seguridad.md | $(BIN)
	$(CC) $(CFLAGS) -DDRIVECORE_OBD_EXTENDED_SERVICES=1 -I$(CORE) $(filter %.c,$^) -o $@

$(BIN)/gnss_test: tests/gnss_test.c $(CORE)/gnss.c $(CORE)/gnss.h | $(BIN)
	$(CC) $(CFLAGS) -I$(CORE) $(filter %.c,$^) -lm -o $@

$(BIN)/elm327_test: tests/elm327_test.c $(CORE)/elm327.c $(CORE)/elm327.h $(CORE)/obd.c $(CORE)/obd.h $(POLICY) | $(BIN)
	$(CC) $(CFLAGS) $(QUIET_POLICY) -I$(CORE) $(filter %.c,$^) -lm -o $@

$(BIN)/telemetry_test: tests/telemetry_test.c $(addprefix $(CORE)/,telemetry.c telemetry.h elm327.c elm327.h obd.c obd.h gnss.c gnss.h dtc_monitor.c dtc_monitor.h) $(POLICY) | $(BIN)
	$(CC) $(CFLAGS) -I$(CORE) $(filter %.c,$^) -lm -o $@

$(BIN)/sync_proto_test: tests/sync_proto_test.c $(CORE)/sync_proto.c $(CORE)/sync_proto.h | $(BIN)
	$(CC) $(CFLAGS) -I$(CORE) $(filter %.c,$^) -o $@

$(BIN)/simulate: tests/simulate.c $(addprefix $(CORE)/,obd.c obd.h telemetry.c telemetry.h gnss.c gnss.h dtc_monitor.c dtc_monitor.h) $(POLICY) | $(BIN)
	$(CC) $(CFLAGS) -I$(CORE) $(filter %.c,$^) -lm -o $@

$(BIN)/simulate_status: tests/simulate_status.c $(addprefix $(CORE)/,sync_proto.c sync_proto.h elm327.c elm327.h obd.h) $(POLICY) | $(BIN)
	$(CC) $(CFLAGS) -I$(CORE) $(filter %.c,$^) -o $@

$(BIN)/elm327_rfcomm: tools/elm327_rfcomm.c $(CLIENT_SRCS) | $(BIN)
	$(CC) $(CFLAGS) -I$(CORE) $(filter %.c,$^) -lm -o $@

MAC ?=
SAMPLES ?= 10
# Protocolo aprendido por VIN: dato personal, queda en build/ (ignorado por git).
PROTOCOL_FILE ?= $(BIN)/protocols.txt
live-rfcomm: $(BIN)/elm327_rfcomm
	@$(BIN)/elm327_rfcomm --mac "$(MAC)" --samples "$(SAMPLES)" --protocol-file "$(PROTOCOL_FILE)"

$(BIN):
	mkdir -p $@

WOKWI := $(BIN)/drivecore
WOKWI_HAL := $(wildcard firmware/arduino/*.h firmware/arduino/*.cpp)
WOKWI_CORE := $(wildcard $(CORE)/*.h) $(filter-out $(CORE)/main.c,$(wildcard $(CORE)/*.c))

.PHONY: wokwi-sketch
wokwi-sketch: $(WOKWI)/drivecore.ino $(addprefix $(WOKWI)/,$(notdir $(WOKWI_CORE) $(WOKWI_HAL))) \
              $(WOKWI)/diagram.json $(WOKWI)/libraries.txt

$(WOKWI):
	mkdir -p $@

$(WOKWI)/drivecore.ino: firmware/wokwi-sketch.ino.inc | $(WOKWI)
	cp $< $@

$(WOKWI)/%: $(CORE)/% | $(WOKWI)
	cp $< $@

$(WOKWI)/%: firmware/arduino/% | $(WOKWI)
	cp $< $@

$(WOKWI)/%: firmware/% | $(WOKWI)
	cp $< $@

# Puente de banco (solo pruebas; el destino definitivo es el ESP32): obd_client en una placa
# Arduino que llega al ELM327 a través de la PC. make bridge-upload BRIDGE_FQBN=... PORT=...
BRIDGE := $(BIN)/bridge
BRIDGE_FQBN ?= esp8266:esp8266:nodemcuv2
PORT ?= /dev/ttyUSB0
BRIDGE_CORE := $(filter $(CORE)/%,$(CLIENT_SRCS)) $(addprefix $(CORE)/,elm327_stream.c elm327_stream.h alerts.c alerts.h)
BRIDGE_HAL := $(addprefix firmware/arduino/,hal_oled.h hal_oled.cpp hal_audio.h hal_audio.cpp)
BRIDGE_FILES := $(BRIDGE)/bridge.ino $(addprefix $(BRIDGE)/,$(notdir $(BRIDGE_CORE) $(BRIDGE_HAL)))

.PHONY: bridge-sketch bridge-build bridge-upload
bridge-sketch: $(BRIDGE_FILES)

$(BRIDGE):
	mkdir -p $@

$(BRIDGE)/bridge.ino: firmware/bench-bridge.ino.inc | $(BRIDGE)
	cp $< $@

$(BRIDGE)/%: $(CORE)/% | $(BRIDGE)
	cp $< $@

$(BRIDGE)/%: firmware/arduino/% | $(BRIDGE)
	cp $< $@

# Una carpeta de compilación por placa: si no, arduino-cli comparte la caché del sketch y
# puede cargar en un ESP8266 la imagen compilada antes para un ESP32.
BRIDGE_OUT = $(BIN)/bridge-out/$(subst :,_,$(BRIDGE_FQBN))

bridge-build: $(BRIDGE_FILES)
	arduino-cli compile --fqbn $(BRIDGE_FQBN) --warnings all --build-path $(BRIDGE_OUT) $(BRIDGE)

bridge-upload: bridge-build
	arduino-cli upload --fqbn $(BRIDGE_FQBN) -p $(PORT) --input-dir $(BRIDGE_OUT) $(BRIDGE)
