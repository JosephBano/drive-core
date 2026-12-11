# DriveCore Mobile

Aplicación móvil (React Native + TypeScript + SQLite) para sincronización local sin Internet con el dispositivo DriveCore.

## Estructura base implementada

| Ruta | Propósito |
| --- | --- |
| `src/types/telemetry.ts` | Tipos TypeScript de `telemetry-v1`, `v2` y `v3`, `session-v1` y `sync-protocol-v1.md`. `TripRecord` distingue los registros por `type` y `version` |
| `src/storage/migrations/*.sql` | Esquema SQLite offline-first (`trips`, `telemetry_samples`, `telemetry_values`, `dtc_events`) con clave primaria idempotente `(trip_id, sequence)` |
| `src/storage/migrate.ts` | Aplica las migraciones pendientes según `PRAGMA user_version` |
| `src/storage/database.ts` | Operaciones de SQLite que necesita la app, con las firmas de `expo-sqlite` |
| `src/storage/sqliteTripStore.ts` | Guarda y lee viajes v1, v2 y v3 |
| `src/sync/syncClient.ts` | Cliente HTTP reanudable por cursor (`after_sequence`) con confirmación explícita (`POST /ack`) tras persistir en SQLite |

Para cambiar el esquema se agrega un archivo `NNN-descripcion.sql`; los publicados no se modifican. La app llama a `migrate(db, migraciones)` al abrir la base, con el contenido de los archivos en orden.

Las pruebas usan SQLite real (`node:sqlite`, Node 24 o posterior): `make test-mobile`.

La especificación completa del protocolo está en [contracts/sync-protocol-v1.md](../contracts/sync-protocol-v1.md).
