PYTHON ?= python3
BIN := build/host
# Compilación de CMake, aparte de los programas y registros de build/host.
CMAKE_OUT := build/cmake

.PHONY: host test test-contracts test-mobile simulate live-rfcomm

# Componentes del firmware, pruebas y herramientas para la PC (tests/CMakeLists.txt).
host:
	@cmake -S tests -B $(CMAKE_OUT) --log-level=WARNING
	@cmake --build $(CMAKE_OUT) --parallel

test: host
	ctest --test-dir $(CMAKE_OUT) --output-on-failure --no-tests=error
	$(BIN)/simulate > $(BIN)/telemetry.jsonl
	$(PYTHON) tests/check_telemetry.py $(BIN)/telemetry.jsonl
	$(BIN)/simulate --v2 > $(BIN)/telemetry-v2.jsonl
	$(PYTHON) tests/check_telemetry.py --v2 $(BIN)/telemetry-v2.jsonl

test-contracts: host
	$(BIN)/simulate > $(BIN)/contract-telemetry.jsonl
	$(BIN)/simulate --v2 > $(BIN)/contract-telemetry-v2.jsonl
	$(BIN)/simulate --v3 > $(BIN)/contract-telemetry-v3.jsonl
	$(BIN)/simulate_status > $(BIN)/contract-sync-status.jsonl
	$(PYTHON) tests/check_contracts.py $(BIN)/contract-telemetry.jsonl \
		$(BIN)/contract-telemetry-v2.jsonl $(BIN)/contract-sync-status.jsonl \
		$(BIN)/contract-telemetry-v3.jsonl
	$(PYTHON) tests/test_contracts_v3.py
	$(PYTHON) tools/vehicle_db.py check
	$(PYTHON) tests/check_vehicle_db.py

test-mobile:
	node --test mobile/tests/*.test.mjs

# La compilación va a stderr. stdout queda reservado para el JSONL de la versión elegida.
TELEMETRY_VERSION ?= 1
simulate:
	@$(MAKE) --no-print-directory host >&2
	@$(BIN)/simulate --v$(TELEMETRY_VERSION)

MAC ?=
SAMPLES ?= 10
# Protocolo aprendido por VIN: dato personal, queda en build/ (ignorado por git).
PROTOCOL_FILE ?= $(BIN)/protocols.txt
# Opcional: archivo nuevo donde guardar cada intercambio (también contiene el VIN).
CAPTURE ?=
live-rfcomm:
	@$(MAKE) --no-print-directory host >&2
	@$(BIN)/elm327_rfcomm --mac "$(MAC)" --samples "$(SAMPLES)" --protocol-file "$(PROTOCOL_FILE)" \
		$(if $(CAPTURE),--capture "$(CAPTURE)")

# Sketches Arduino: los componentes y el HAL se copian a una sola carpeta, así que los
# nombres de archivo no se repiten entre componentes. La tabla de vehicle-db/ se genera ahí.
TARGETS := firmware/targets
CORE := $(wildcard firmware/components/*/include/*.h firmware/components/*/src/*.c)
WOKWI_FILES := $(CORE) $(wildcard $(TARGETS)/arduino/*)
BRIDGE_FILES := $(CORE) $(wildcard $(TARGETS)/arduino/hal_oled.* $(TARGETS)/arduino/hal_audio.*)
# $(call remove_stale,carpeta,archivos): quita del sketch el código que ya no está en el repo;
# arduino-cli compila todo lo que encuentra.
remove_stale = rm -f $(filter-out $(addprefix $(1)/,$(notdir $(2)) obd_params.h obd_params.c),$(wildcard $(1)/*.c $(1)/*.h $(1)/*.cpp))

.PHONY: wokwi-sketch bridge-sketch bridge-build bridge-upload

WOKWI := $(BIN)/drivecore
wokwi-sketch:
	@mkdir -p $(WOKWI)
	$(call remove_stale,$(WOKWI),$(WOKWI_FILES))
	cp -u $(WOKWI_FILES) firmware/diagram.json $(TARGETS)/wokwi/libraries.txt $(WOKWI)
	cp -u $(TARGETS)/wokwi/wokwi-sketch.ino.inc $(WOKWI)/drivecore.ino
	$(PYTHON) tools/gen_params.py $(WOKWI)

# Puente de banco (solo pruebas; el destino definitivo es el ESP32): obd_client en una placa
# Arduino que llega al ELM327 a través de la PC. make bridge-upload BRIDGE_FQBN=... PORT=...
BRIDGE := $(BIN)/bridge
BRIDGE_FQBN ?= esp8266:esp8266:nodemcuv2
PORT ?= /dev/ttyUSB0
bridge-sketch:
	@mkdir -p $(BRIDGE)
	$(call remove_stale,$(BRIDGE),$(BRIDGE_FILES))
	cp -u $(BRIDGE_FILES) $(BRIDGE)
	cp -u $(TARGETS)/bench/bench-bridge.ino.inc $(BRIDGE)/bridge.ino
	$(PYTHON) tools/gen_params.py $(BRIDGE)

# Una carpeta de compilación por placa: si no, arduino-cli comparte la caché del sketch y
# puede cargar en un ESP8266 la imagen compilada antes para un ESP32.
BRIDGE_OUT = $(BIN)/bridge-out/$(subst :,_,$(BRIDGE_FQBN))

bridge-build: bridge-sketch
	arduino-cli compile --fqbn $(BRIDGE_FQBN) --warnings all --build-path $(BRIDGE_OUT) $(BRIDGE)

bridge-upload: bridge-build
	arduino-cli upload --fqbn $(BRIDGE_FQBN) -p $(PORT) --input-dir $(BRIDGE_OUT) $(BRIDGE)
