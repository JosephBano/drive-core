# DriveCore Mobile

Aplicación móvil (React Native + TypeScript + SQLite) para sincronización local sin Internet con el dispositivo DriveCore.

## Estructura base implementada

| Ruta | Propósito |
| --- | --- |
| `src/types/telemetry.ts` | Tipos TypeScript alineados con `contracts/telemetry-v1.schema.json`, `telemetry-v2.schema.json` y `sync-protocol-v1.md` |
| `src/storage/schema.sql` | Esquema SQLite offline-first (`trips`, `telemetry_samples`, `dtc_events`) con clave primaria idempotente `(trip_id, sequence)` |
| `src/sync/syncClient.ts` | Cliente HTTP reanudable por cursor (`after_sequence`) con confirmación explícita (`POST /ack`) tras persistir en SQLite |

La especificación completa del protocolo está en [contracts/sync-protocol-v1.md](../contracts/sync-protocol-v1.md).
