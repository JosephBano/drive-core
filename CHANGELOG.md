# Changelog

Todos los cambios notables de **DriveCore** se documentan en este archivo.

El formato se basa en [Keep a Changelog](https://keepachangelog.com/es-ES/1.1.0/)
y este proyecto sigue [Versionado Semántico](https://semver.org/lang/es/).

## [Unreleased]

### Añadido
- Política de servicios OBD permitidos y limitador de cadencia en transporte (`firmware/components/obd`).
- Arquitectura de firmware por componentes ESP-IDF con dependencias declaradas (`obd`, `elm327`, `telemetry`, `device`).
- Desacople del ciclo del dispositivo respecto al adaptador ELM327 mediante `vehicle_adapter_t`.
- Catálogo de parámetros en `vehicle-db/` con generación de tabla C y descubrimiento de PIDs soportados (SAE J1979).
- Esquemas JSON para `telemetry-v1`, `telemetry-v2`, `telemetry-v3`, `session-v1` y `sync-status-v1` con validación automatizada.
- Salida `telemetry-v3` seleccionable en ESP32 y en el simulador, con cabecera `session-v1` y un archivo JSONL por viaje en la microSD.
- Cliente de sincronización reanudable y esquema SQLite offline-first en `mobile/`.
- Sincronización de viajes `telemetry-v3` en `mobile/`: tipos, migraciones de SQLite y almacén de viajes compatible con v1 y v2.
- Modo captura: registro crudo de los intercambios con el ELM327 en la microSD (`CAPTURE on|off`) o desde Linux (`--capture`), con rotación, y `tools/capture_report.py` para resumirlo en el reporte de un vehículo.
- Fuente SAE J1979-2 (OBD sobre UDS): detección automática, PID por `22 F4xx` y DTC por `19 42`/`19 55`, con la espera de "respuesta pendiente" (`7F xx 78`). Probada solo en simulador (`docs/j1979-2.md`).
- Lectura del receptor GNSS por UART en el ESP32: posición real en la telemetría v2 y v3, con caducidad, y su estado en `STATUS`. Falta probarla con el módulo conectado.
- Guía de contribución (`CONTRIBUTING.md`), plantillas de issues/PR, escaneo de secretos con Gitleaks, sanitizers (ASan/UBSan), análisis estático (`cppcheck`, `ruff`), SonarQube Cloud y flujo automático de versionado en GitHub Releases.
