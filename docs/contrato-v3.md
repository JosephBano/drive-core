# Propuesta: contrato de telemetría v3

**Estado:** propuesta. El esquema definitivo se crea en el issue de M2 ([roadmap.md](roadmap.md)).

## Problema

El contrato v2 tiene campos fijos (`rpm`, `speed_kmh`, `coolant_c` y el opcional `battery_v`) y un único `source`. Eso funciona para tres PIDs del servicio 01, pero no escala:

- Cada parámetro nuevo obliga a cambiar el esquema, el serializador C, los tipos de TypeScript y la tabla SQLite.
- No se puede expresar que un mismo valor venga de fuentes distintas según el vehículo: el servicio 01 en el Aveo, J1979-2 en un vehículo nuevo o un perfil ampliado en la RAV4.
- No identifica el vehículo, el protocolo ni el perfil con que se obtuvo la muestra.

## Diseño propuesto

Hay dos tipos de registro en el mismo JSONL del viaje. El primero de cada viaje es una **sesión**; los siguientes son **muestras**.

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
  "catalog_version": 3,
  "supported_pids": ["01:0C", "01:0D", "01:05", "01:04"]
}
```

- `vin` es opcional: el Racer o un vehículo sin servicio 09 no lo tienen. Es dato personal: no sale del teléfono hacia servicios externos.
- `protocol` usa los mismos identificadores que `sync-status-v1` (`elm327_protocol_id()` en el firmware).
- `profile` es opcional: sin perfil solo se usan parámetros estándar.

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
- **La unidad la fija el catálogo**, no la muestra, para ahorrar bytes. `vehicle-db/standards/` define `engine.rpm` en `rpm` y `engine.coolant_temp` en `°C`. Unidades canónicas: rpm, km/h, °C, kPa, V, %, g/s, grados, s.
- **`src`** indica la fuente: `sim`, `j1979`, `j1979-2`, `enhanced`, `adapter` (lecturas del propio adaptador, como `ATRV`), `can-broadcast` o `aldl`. Sirve para depurar y para la confianza del dato, pero los consumidores deben poder ignorarlo.
- **Ausencia en lugar de `null`:** si un parámetro no se pudo leer en esa muestra, no aparece.
- `uptime_ms` es el tiempo monotónico desde el arranque. La hora absoluta sale del GNSS o del teléfono al sincronizar.
- `additionalProperties: false` en el sobre de la muestra; `params` admite cualquier ID que cumpla el patrón.

## Compatibilidad y migración

1. El firmware conserva la salida v2 por defecto. v3 se activa por configuración y pasa a ser el valor por defecto cuando la app lo soporte.
2. La app acepta v1, v2 y v3, y distingue por `version`/`type`.
3. SQLite agrega una tabla de valores por parámetro, sin romper `telemetry_samples`:

   ```sql
   CREATE TABLE telemetry_values (
     trip_id TEXT NOT NULL,
     sequence INTEGER NOT NULL,
     param_id TEXT NOT NULL,
     value REAL NOT NULL,
     src TEXT NOT NULL,
     PRIMARY KEY (trip_id, sequence, param_id),
     FOREIGN KEY (trip_id) REFERENCES trips(trip_id) ON DELETE CASCADE
   );
   ```

4. `sync-protocol` sube de versión solo si cambian los endpoints. El cursor `(trip_id, sequence)` se mantiene.

## Tamaño

Una muestra con 4 parámetros ocupa unos 250 bytes, frente a unos 150 en v2. A 1 muestra/s son unos 0,9 MB por hora en la microSD, aceptable. Si llegara a ser un problema, se evaluará una variante compacta (CBOR o claves numéricas del catálogo) sin cambiar el modelo.

## Preguntas abiertas

- ¿Vale la pena incluir la calidad del dato (p. ej. `"stale": true` si el valor viene de una lectura anterior)?
- ¿Los DTC deben tener su propio registro (`type: "dtc"`) con el servicio de origen (03/07/0A)?
