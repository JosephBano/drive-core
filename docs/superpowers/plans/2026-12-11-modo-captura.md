# Modo captura (M3.0) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Guardar cada intercambio con el ELM327 y resumirlo en un reporte para validar vehículos.

**Architecture:** `elm327_capture` envuelve `exchange` y entrega una línea JSON por intercambio. `capture_log` las agrupa, nombra y rota sobre un sistema de archivos inyectado. El ESP32 los une con la microSD; la herramienta de Linux escribe un archivo simple. `capture_report.py` lee el resultado.

**Tech Stack:** C11, ESP-IDF v5.5.4 (FATFS, NVS), Python 3.12 (solo biblioteca estándar).

**Spec:** `docs/superpowers/specs/2026-12-11-modo-captura-design.md`

## Global Constraints

- Campos: `uptime_ms` (al enviar), `latency_ms`, `tx` (sin CR), `rx`, `status`.
- 4 MB por archivo, 64 MB en total; se borran solo archivos `capture-*.jsonl`, del más antiguo al más nuevo.
- Apagado por defecto; `CAPTURE on|off` en consola y NVS. No graba en reposo ni en SIM.
- Un fallo de la captura nunca detiene la telemetría ni cambia el resultado de un intercambio.
- El VIN no aparece en el reporte, en fixtures ni en el repositorio (solo el ficticio `ELM327_FAKE_VIN`).
- `firmware/components` se copia a sketches de Arduino (ESP8266): C11 portable, sin POSIX.
- Comentarios y mensajes en español; asuntos de commit en inglés, Conventional Commits, ≤ 72 caracteres.

## Review Focus

- El enlace cae a mitad de respuesta → queda el `rx` parcial con `no_response` (Task 1).
- La tarjeta está casi llena o falla → la captura se suspende sola y deja espacio a la telemetría (Task 3).
- Corte de energía al escribir → el reporte cuenta la línea rota y sigue (Task 5).
- El vehículo nunca responde → reporte válido, sin PIDs ni divisiones por cero (Task 5).
- Dos ECU en CAN (Tiida) → PIDs separados por ECU (Task 5).

---

### Task 1: Captura de intercambios

**Files:** Create `firmware/components/elm327/{include/elm327_capture.h,src/elm327_capture.c}`, `tests/elm327_capture_test.c`; Modify `tests/CMakeLists.txt` (enlazar `elm327`; añadir `elm327_fake.c`).

**Interfaces — Produces:**

```c
#define ELM327_CAPTURE_LINE_MAX 2560
typedef struct {
    bool (*exchange)(void *context, const char *command, char *response, size_t capacity,
                     uint32_t timeout_ms);
    void *exchange_context;
    uint32_t (*now_ms)(void *context);
    void *clock_context;
    void (*emit)(void *context, const char *line, size_t length); // incluye '\n'
    void *emit_context;
} elm327_capture_io_t;
typedef struct {
    elm327_capture_io_t io;
    bool enabled;
    uint64_t uptime_ms;
    uint32_t last_ms;
    char line[ELM327_CAPTURE_LINE_MAX];
} elm327_capture_t;
bool elm327_capture_init(elm327_capture_t *capture, const elm327_capture_io_t *io); // enabled = false
bool elm327_capture_exchange(void *context, const char *command, char *response,
                             size_t capacity, uint32_t timeout_ms); // context: elm327_capture_t
```

`status`: `ok`, `empty`, `no_data`, `stopped`, `unable_to_connect`, `bus_error`, `unknown_command`, `format`, `overflow` (de `elm327_reply_ecus`; en AT, `unknown_command` si hay `?`), y `no_response` si `exchange` devolvió false.

- [ ] **Step 1: Pruebas** en `tests/elm327_capture_test.c`:
  - `010C` de 1000 a 1330 ms con `86F111410C0C9600\r\r>` → `{"uptime_ms":1000,"latency_ms":330,"tx":"010C","rx":"86F111410C0C9600\r\r>","status":"ok"}\n` (los `\r` como escape JSON).
  - Cada texto de error da su `status`; `ATRV` con `?` → `unknown_command`; `ATZ` → `ok`.
  - `exchange` false con `"86F1"` parcial → devuelve false, `rx` `"86F1"`, `no_response`.
  - `exchange` false sin tocar el búfer (lleno de basura) → `rx` `""`.
  - `"`, `\` y `0xFF` se escapan; 383 bytes `0xFF` caben enteros.
  - `enabled = false` → mismo resultado y ningún `emit`.
  - El reloj de 32 bits da la vuelta → `uptime_ms` sigue creciendo.
  - Un `obd_client`/`elm327_initialize` completo sobre `elm327_fake` da lo mismo con y sin captura.
- [ ] **Step 2:** `make test` → no compila (`elm327_capture.h`).
- [ ] **Step 3:** Implementar.
- [ ] **Step 4:** `make test` → todo pasa.
- [ ] **Step 5:** Commit `feat(elm327): capture raw adapter exchanges as JSON lines`.

### Task 2: Captura desde Linux

**Files:** Modify `tools/elm327_rfcomm.c`, `Makefile` (`live-rfcomm`, `CAPTURE ?=`), `.gitignore` (`capture-*.jsonl`).

**Interfaces — Consumes:** Task 1.

- [ ] **Step 1:** `--capture <archivo>`: crea con `O_CREAT | O_EXCL`, modo `0600`; si existe, error y salida 2. Vuelca cada línea. Si falla la escritura, avisa una vez y apaga la captura.
- [ ] **Step 2:** Verificar: archivo existente → salida 2 sin tocarlo; `--help` lo menciona; con una MAC inexistente el archivo queda `0600` y con líneas `no_response`.
- [ ] **Step 3:** Commit `feat(tools): add capture option to the RFCOMM client`.

### Task 3: Archivos y rotación

**Files:** Create `firmware/components/device/{include/capture_log.h,src/capture_log.c}`, `tests/capture_log_test.c`.

**Interfaces — Produces:**

```c
#define CAPTURE_LOG_BUFFER 4096
#define CAPTURE_LOG_NAME_MAX 64
typedef struct {
    bool (*append)(void *context, const char *name, const char *data, size_t length);
    bool (*list)(void *context, void (*visit)(void *arg, const char *name, uint64_t size), void *arg);
    bool (*remove)(void *context, const char *name);
    bool (*free_bytes)(void *context, uint64_t *bytes);
    void *context;
} capture_fs_t;
typedef struct { uint32_t max_file; uint64_t max_total; uint64_t reserve; } capture_limits_t;
#define CAPTURE_LIMITS_DEFAULT {4u << 20, 64ull << 20, 32ull << 20}
bool capture_log_init(capture_log_t *log, capture_fs_t fs, const capture_limits_t *limits);
void capture_log_set_trip(capture_log_t *log, const char *trip_id); // vuelca lo del anterior
void capture_log_add(capture_log_t *log, const char *line, size_t length);
bool capture_log_flush(capture_log_t *log); // false si la captura está suspendida (log->failed)
```

Nombres: `capture-<trip>.jsonl` y, al llegar a `max_file`, `capture-<trip>-002.jsonl`… Antigüedad: orden del nombre sin `.jsonl` (el ID empieza por el número de arranque). Al abrir un archivo se borra el más antiguo mientras `total + max_file > max_total` o `libre < reserve + max_file`; si no queda nada que borrar, o algo falla, `failed = true`.

- [ ] **Step 1: Pruebas** con un sistema de archivos en memoria:
  - Nada se escribe hasta `flush` o hasta llenar el búfer; nunca se parte una línea entre archivos.
  - Al superar `max_file` sigue en `-002`; ningún archivo lo supera.
  - El total nunca supera `max_total`; se borra primero el más antiguo, y `X` antes que `X-002`.
  - `telemetry.jsonl`, `t….jsonl` y `capture-otra.txt` nunca se borran, ni el archivo actual.
  - Poco espacio libre sin capturas que borrar → `failed` y ningún `append`.
  - `append`, `list` o `remove` fallan → `failed`, y después no se toca más el sistema de archivos.
  - Cambio de viaje → lo pendiente va al archivo anterior; mismo ID → sigue en el mismo.
  - ID inválido (`../x`) → no se escribe nada.
- [ ] **Step 2:** `make test` → no compila.
- [ ] **Step 3:** Implementar.
- [ ] **Step 4:** `make test` → pasa.
- [ ] **Step 5:** Commit `feat(device): add rotating capture log with size limits`.

### Task 4: Firmware del ESP32

**Files:** Modify `firmware/components/telemetry/{include/telemetry_v3.h,src/telemetry_v3.c}`, `firmware/components/device/{include/obd_client.h,src/obd_client.c}`, `firmware/main/{main.c,device_config.*,hal_storage.h,hal_storage_idf.c}`; Test `tests/obd_client_test.c`, `tests/telemetry_v3_test.c`.

**Interfaces — Consumes:** Tasks 1 y 3. **Produces:**

```c
void telemetry_format_trip_id(char id[TELEMETRY_TRIP_ID_MAX + 1], uint64_t boot_id, uint32_t number);
// Viaje v3 en curso o, si aún no empieza, el siguiente. false en v2.
bool obd_client_trip_id(const obd_client_t *client, char id[TELEMETRY_TRIP_ID_MAX + 1]);
capture_fs_t hal_storage_capture_fs(void);
bool device_config_save_capture(bool capture); // NVS "capture"; device_config_t.capture
```

- [ ] **Step 1: Pruebas:** `telemetry_format_trip_id(id, 0x112345678, 2)` → `t0000000112345678-00000002`; antes de la primera muestra `obd_client_trip_id` da el ID que después trae `session-v1`, y tras el reposo el siguiente; en v2 devuelve false.
- [ ] **Step 2:** Verlas fallar, implementar, `make test`.
- [ ] **Step 3:** HAL: rutas bajo `/sdcard`; sus fallos **no** tocan `sd_ready`.
- [ ] **Step 4:** `main.c`: `elm327_adapter_init` recibe `elm327_capture_exchange`. Antes de cada paso fija `capture.enabled = configurada && estado != POWER_SLEEP` y el viaje; después, `capture_log_flush`. En v2 el número de viaje sube al entrar en reposo. El número de arranque se reserva una sola vez, compartido con v3. `CAPTURE on|off` sin reiniciar; `STATUS` muestra `capture=on|off|error`. Vaciar el búfer antes de cada `esp_restart`.
- [ ] **Step 5:** Commit `feat(firmware): record raw OBD captures on the microSD`.

### Task 5: Reporte

**Files:** Create `tools/capture_report.py`, `tests/test_capture_report.py`.

**Interfaces — Produces:** `python3 tools/capture_report.py <captura>...` → Markdown en stdout; salida 0, 1 (sin intercambios válidos) o 2 (argumentos o archivo ilegible). `report(paths) -> str`.

Secciones: `## Captura`, `## Identificación` (adaptador, ATDPN, VIN sí/no/no consultado), `## PIDs soportados (servicio 01)` (máscaras y lista con nombres de `vehicle-db/standards/`, por ECU), `## Solicitudes` (por comando OBD: n, mediana, p95, máx, `NO DATA`, errores) y `## Calidad` (tasa de `NO DATA`, errores por `status`, respuestas negativas, muestras/s según `010C`).

- [ ] **Step 1: Pruebas** (`unittest`, capturas en un directorio temporal):
  - Aveo: `86F1114100BE3EB811xx` + `0120` → ECU `11` y los 18 PIDs de `docs/vehiculos.md`, sin `20`.
  - CAN: `7E8064100…` y `7E9064100…` en la misma respuesta → dos ECU; 29 bits `18DAF110` → ECU `18DAF110`.
  - Línea final cortada → `1 línea ilegible` y el resto se reporta; campos ausentes o de otro tipo → ilegible.
  - Solo `ATZ` + `UNABLE TO CONNECT` → `Sin datos` en PIDs, salida 0; archivo vacío → salida 1.
  - 4 solicitudes OBD, 1 `NO DATA` → `1 de 4 (25,0 %)`; latencias 100, 200, 300, 400 → mediana 250, máx 400.
  - El VIN ficticio no aparece ni en ASCII ni en hex; `VIN disponible: sí`.
- [ ] **Step 2:** `python3 -m unittest tests/test_capture_report.py` → falla. Implementar → pasa. `uvx ruff check tools tests` limpio.
- [ ] **Step 3:** Commit `feat(tools): summarize captures in a vehicle report`.

### Task 6: Documentación

**Files:** Modify `docs/vehiculos.md`, `docs/roadmap.md` (M3.0), `docs/seguridad.md`, `README.md`, `CHANGELOG.md`.

- [ ] **Step 1:** La plantilla usa la salida del reporte en PIDs y recorrido, con el comando exacto. README: uso en ESP32 y Linux, y que la captura contiene el VIN.
- [ ] **Step 2:** `make test test-contracts test-mobile PYTHON="uv run --with-requirements tests/requirements.txt python3"`, sanitizers, unittest y ruff.
- [ ] **Step 3:** Commit `docs: document capture mode and vehicle report`.
