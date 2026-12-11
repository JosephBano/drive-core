# Contrato de telemetría v3

Los esquemas de referencia son [session-v1](../contracts/session-v1.schema.json) y [telemetry-v3](../contracts/telemetry-v3.schema.json).

## Problema

El contrato v2 tiene campos fijos (`rpm`, `speed_kmh`, `coolant_c` y el opcional `battery_v`) y un único `source`. Eso funciona para tres PIDs del servicio 01, pero no escala:

- Cada parámetro nuevo obliga a cambiar el esquema, el serializador C, los tipos de TypeScript y la tabla SQLite.
- No se puede expresar que un mismo valor venga de fuentes distintas según el vehículo: el servicio 01 en el Aveo, J1979-2 en un vehículo nuevo o un perfil ampliado en la RAV4.
- No identifica el vehículo, el protocolo ni el perfil con que se obtuvo la muestra.

## Formato del viaje

Hay dos tipos de registro en el mismo JSONL del viaje. El primero de cada viaje es una **sesión**; los siguientes son **muestras**.

En el ESP32, el viaje comienza con la primera muestra tras arrancar o salir de reposo.
Una reconexión del adaptador durante la marcha conserva el viaje y su secuencia. Cada viaje
empieza en la secuencia 0, se emite por UART y se guarda en un archivo `<trip_id>.jsonl` en la microSD.
El identificador combina un contador de arranque reservado en NVS, un valor del generador del
ESP32 y el número de viaje dentro del arranque. El contador distingue reinicios en modo SIM
mientras se conserve la NVS del dispositivo.

### Registro de sesión (`session-v1`)

```json
{
  "type": "session",
  "version": 1,
  "trip_id": "trip-0007",
  "device_id": "drivecore-esp32-01",
  "firmware": "0.4.0+ca1f948",
  "vehicle": {
    "vin": "KL1TD5DE0EB000000",
    "protocol": "iso14230-4-kwp-fast",
    "profile": { "id": "chevrolet/aveo-family-2014", "version": 1 }
  },
  "catalog_version": 1,
  "supported_pids": ["01:0C", "01:0D", "01:05", "01:04"]
}
```

- `vin` es opcional: el Racer o un vehículo sin servicio 09 no lo tienen. Es dato personal: no sale del teléfono hacia servicios externos.
- `protocol` usa los mismos identificadores que `sync-status-v1` (`obd_protocol_id()` en el firmware).
- `trip_id` admite hasta 31 caracteres ASCII de letras, dígitos, punto, guion y guion bajo. Los segmentos de ruta `.` y `..` están reservados.
- `catalog_version` identifica la revisión del conjunto de definiciones que se incorporó al firmware. La revisión inicial es 1 y se mantiene en [CATALOG_VERSION](../vehicle-db/CATALOG_VERSION). Se incrementa cuando cambian las definiciones publicadas. El campo `version` de cada archivo de parámetros identifica el formato de ese archivo.
- `supported_pids` usa hexadecimal en mayúsculas: `SS:PP` para PIDs de un byte y `22:DDDD` para DIDs de dos bytes (por ejemplo, `22:F40C`). Las máscaras de disponibilidad del servicio 01 (00, 20, …, E0) se excluyen. Si el descubrimiento no obtuvo respuesta se omite la propiedad. Una lista vacía indica que se conoce la ausencia de identificadores.
- En modo solo GNSS se omite `protocol`, se envía `supported_pids: []` y las muestras llevan `params: {}`.
- `profile` es opcional: su ID tiene hasta 64 caracteres y sigue la forma `marca/modelo-año`, con letras ASCII minúsculas, dígitos y guiones.

### Registro de muestra (`telemetry-v3`)

```json
{
  "type": "sample",
  "version": 3,
  "sequence": 42,
  "uptime_ms": 42150,
  "params": {
    "engine.rpm": { "v": 812.25, "src": "j1979" },
    "vehicle.speed": { "v": 0, "src": "j1979" },
    "engine.coolant_temp": { "v": 88, "src": "j1979" },
    "engine.load": { "v": 21.6, "src": "j1979" }
  },
  "gnss": { "valid": true, "lat": 4.7110, "lon": -74.0721, "speed_kmh": 0.4 },
  "dtcs": ["P0118"]
}
```

### Reglas

- **ID estable por parámetro**, con el patrón `^[a-z]+(\.[a-z0-9_]+)+$` (`engine.rpm`, `transmission.temp`, `wheel.speed_fl`). Un ID nunca cambia de significado ni de unidad.
- Para una definición `bitfield`, cada campo se publica como `<id>.<campo>`, por ejemplo `obd.monitor_status.mil` y `obd.monitor_status.dtc_count`. El ID padre identifica el grupo. Las banderas de un bit se transmiten como los números 0 y 1 y los campos más anchos como enteros sin signo.
- Con fix GNSS, `lat` y `lon` son obligatorios y `speed_kmh` es opcional. Sin fix se transmite únicamente `{"valid": false}`. Cada código aparece a lo sumo una vez en `dtcs` por muestra.
- **La unidad la fija el catálogo**, no la muestra, para ahorrar bytes. `vehicle-db/standards/` define `engine.rpm` en `rpm` y `engine.coolant_temp` en `°C`. Unidades canónicas: rpm, km/h, °C, kPa, V, %, g/s, grados, s.
- **`src`** indica la fuente: `sim`, `j1979`, `j1979-2`, `enhanced`, `adapter` (lecturas del propio adaptador, como `ATRV`), `can-broadcast` o `aldl`. Sirve para depurar y para la confianza del dato, pero los consumidores deben poder ignorarlo.
- **Ausencia en lugar de `null`:** si un parámetro no se pudo leer en esa muestra, no aparece.
- `uptime_ms` es el tiempo monotónico desde el arranque. La hora absoluta sale del GNSS o del teléfono al sincronizar.
- `additionalProperties: false` en el sobre de la muestra; `params` admite IDs escalares del catálogo que cumplan el patrón.

## Compatibilidad y migración

1. El firmware conserva la salida v2 por defecto. `TELEMETRY 3` activa v3 en el ESP32 y guarda la selección en NVS. `TELEMETRY 2` vuelve a v2. El cambio se aplica al reiniciar.
2. La app acepta v1, v2 y v3, y distingue por `version`/`type`.
3. SQLite agrega una tabla de valores por parámetro (`telemetry_values`) y las columnas de sesión
   en `trips`. La migración [002-telemetry-v3.sql](../mobile/src/storage/migrations/002-telemetry-v3.sql)
   conserva los viajes ya sincronizados. `telemetry_samples` tiene una fila por muestra de
   cualquier versión: `rpm`, `speed_kmh`, `coolant_c` y `source` solo son obligatorios en v1 y v2.
4. `sync-protocol` sube de versión solo si cambian los endpoints. El cursor `(trip_id, sequence)` se mantiene. La sesión viaja en la primera página de muestras, como describe [sync-protocol-v1](../contracts/sync-protocol-v1.md).

## Tamaño

`make test-contracts` valida el viaje que genera el simulador v3 y mide cada línea de muestra,
incluido el LF. El recorrido de 20 muestras, con cuatro parámetros, GNSS y hasta tres DTC,
dio estas medidas.

| Salida | Mínimo | Promedio | Máximo |
| --- | ---: | ---: | ---: |
| v2 | 188 B | 198,65 B | 215 B |
| v3 | 314 B | 326,3 B | 343 B |

La cabecera v3 de la simulación añade 192 bytes por viaje. A una muestra por segundo, el
promedio equivale a unos 1,17 MB por hora. El tamaño en el ESP32 depende de las lecturas válidas
de cada ciclo, los DTC y los metadatos de sesión.

## Calidad de lectura y DTC

- Cada muestra incluye solo lecturas obtenidas en ese ciclo. Una lectura fallida se omite, por lo que no se necesita un indicador `stale`.
- Los códigos de diagnóstico se conservan en `dtcs` dentro de la muestra. Esta versión registra el código y no distingue el servicio de origen (03/07/0A).
