# Protocolo de sincronización local DriveCore v1

Define el intercambio local entre el dispositivo **DriveCore (ESP32)** y la aplicación **DriveCore Mobile (React Native + SQLite)** sin depender de Internet ni nube.

## Transporte y descubrimiento
- **Descubrimiento:** BLE (anuncio con `device_id` y estado de viajes pendientes) o Wi-Fi AP local del ESP32 (`DriveCore-XXXX`, IP por defecto `192.168.4.1`).
- **Transferencia masiva:** HTTP REST sobre Wi-Fi local (mayor ancho de banda que BLE para archivos JSONL de la microSD).
- **Tiempo real (opcional):** WebSocket en `/api/v1/live` emitiendo muestras `telemetry-v2`.

## Principios de integridad
1. **Reanudable:** cada descarga usa cursor `after_sequence` y `limit` para continuar tras cortes de conexión sin reenviar todo el viaje.
2. **Idempotente:** el cliente móvil guarda muestras con clave primaria `(trip_id, sequence)` en SQLite.
3. **Confirmación explícita (ACK):** el ESP32 solo marca un viaje como sincronizado cuando el móvil confirma `last_sequence` y `sample_count`. Nunca se borran viajes no confirmados.

## Endpoints HTTP

### 1. `GET /api/v1/status`
Devuelve estado actual del dispositivo (refleja lo mismo que la pantalla OLED):
```json
{
  "protocol_version": 1,
  "device_id": "drivecore-esp32-01",
  "firmware_version": "v1.0",
  "sd_ok": true,
  "obd_reading": true,
  "gnss_fix": true,
  "audio_muted": false,
  "pending_trips": 2,
  "active_dtcs": ["P0118"],
  "vin": "1D4GP00R55B123456",
  "protocol": "iso14230-4-kwp-fast",
  "supported_pids": ["01", "05", "0C", "0D"]
}
```

`vin`, `protocol` y `supported_pids` son opcionales (cambio compatible dentro de v1):

- `vin` aparece cuando el vehículo responde al servicio `09 02` con un VIN válido de 17 caracteres. Muchos KWP2000 antiguos no lo implementan: el campo se omite, no es un error. **El VIN identifica el vehículo y es dato personal**: el dispositivo y la app lo usan localmente y nunca lo envían a servicios externos.
- `protocol` aparece cuando el adaptador detectó el protocolo (`ATDPN`, tras la primera respuesta OBD). Valores en `sync-status-v1.schema.json`.
- `supported_pids` aparece cuando el vehículo informó qué PIDs del servicio `01` implementa (máscaras `01 00`, `01 20`…), unidos los de todas sus ECU. DriveCore solo consulta los de esa lista; si falta, los consulta todos.

### 2. `GET /api/v1/trips`
Lista los viajes almacenados en microSD:
```json
{
  "trips": [
    {
      "trip_id": "trip-0001",
      "sample_count": 360,
      "synced": false,
      "active_dtcs": ["P0118"]
    }
  ]
}
```

### 3. `GET /api/v1/trips/{trip_id}/samples?after_sequence=-1&limit=100`
Devuelve un bloque paginado de muestras (`telemetry-v1`, `telemetry-v2` o `telemetry-v3`):
```json
{
  "trip_id": "trip-0001",
  "next_sequence": 0,
  "has_more": true,
  "samples": [
    {"version":1,"source":"simulated","sequence":0,"rpm":800.00,"speed_kmh":0,"coolant_c":70}
  ]
}
```

En un viaje v3, la página que empieza en `after_sequence=-1` lleva como primer elemento de `samples` el registro de sesión (`session-v1`), igual que en el JSONL de la microSD. La sesión no tiene secuencia: no cuenta para `limit`, `next_sequence` ni `sample_count`.

El cliente distingue los registros por `type` y `version`. Si recibe uno que no conoce, no confirma el viaje.

En cada página con muestras, `next_sequence` es la secuencia de la última y es mayor que `after_sequence`. Si `has_more` es `true`, la página trae al menos una muestra, sin contar la sesión. El cliente descarta la página y no confirma el viaje si esto no se cumple, si `trip_id` es otro o si un viaje v3 empieza sin sesión.

### 4. `POST /api/v1/trips/{trip_id}/ack`
El móvil confirma que persistió el viaje completo en SQLite. `sample_count` son las muestras que guardó; si son menos que las anunciadas en `GET /trips`, no confirma:
```json
{
  "trip_id": "trip-0001",
  "last_sequence": 359,
  "sample_count": 360
}
```
Respuesta del dispositivo:
```json
{
  "accepted": true,
  "trip_id": "trip-0001",
  "synced": true
}
```
