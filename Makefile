CC ?= cc
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -pedantic
CORE := firmware/main
BIN := build/host

.PHONY: test simulate

test: $(BIN)/obd_test $(BIN)/gnss_test $(BIN)/elm327_test $(BIN)/sync_proto_test $(BIN)/simulate
	$(BIN)/obd_test
	$(BIN)/gnss_test
	$(BIN)/elm327_test
	$(BIN)/sync_proto_test
	$(BIN)/simulate > $(BIN)/telemetry.jsonl
	python3 tests/check_telemetry.py $(BIN)/telemetry.jsonl

simulate: $(BIN)/simulate
	@$(BIN)/simulate

$(BIN)/obd_test: tests/obd_test.c $(CORE)/obd.c $(CORE)/obd.h | $(BIN)
	$(CC) $(CFLAGS) -I$(CORE) $(filter %.c,$^) -lm -o $@

$(BIN)/gnss_test: tests/gnss_test.c $(CORE)/gnss.c $(CORE)/gnss.h | $(BIN)
	$(CC) $(CFLAGS) -I$(CORE) $(filter %.c,$^) -lm -o $@

$(BIN)/elm327_test: tests/elm327_test.c $(CORE)/elm327.c $(CORE)/elm327.h $(CORE)/obd.c $(CORE)/obd.h | $(BIN)
	$(CC) $(CFLAGS) -I$(CORE) $(filter %.c,$^) -lm -o $@

$(BIN)/sync_proto_test: tests/sync_proto_test.c $(CORE)/sync_proto.c $(CORE)/sync_proto.h | $(BIN)
	$(CC) $(CFLAGS) -I$(CORE) $(filter %.c,$^) -o $@

$(BIN)/simulate: tests/simulate.c $(CORE)/obd.c $(CORE)/telemetry.c $(CORE)/obd.h $(CORE)/telemetry.h | $(BIN)
	$(CC) $(CFLAGS) -I$(CORE) $(filter %.c,$^) -o $@

$(BIN):
	mkdir -p $@

.PHONY: wokwi-sketch

wokwi-sketch: $(BIN)/drivecore.ino

$(BIN)/drivecore.ino: $(CORE)/obd.h $(CORE)/telemetry.h $(CORE)/gnss.h $(CORE)/elm327.h $(CORE)/obd.c $(CORE)/telemetry.c $(CORE)/gnss.c $(CORE)/elm327.c firmware/wokwi-sketch.ino.inc | $(BIN)
	{ printf '#include <Arduino.h>\n'; sed '/^#include "/d' $^; } > $@
