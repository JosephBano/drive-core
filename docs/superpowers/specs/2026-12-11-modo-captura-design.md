# M3.0 · Modo captura (issue #18)

Estado: aprobado el 2026-12-11.

## Intención

Guardar qué se pidió al adaptador y qué respondió, no solo el valor decodificado, para
validar cada vehículo (M3.1 en adelante) y estudiar después parámetros ampliados (M4.3, M4.4).

## Objetivos

- Registro crudo opcional en la microSD (ESP32) o en un archivo (herramienta de Linux).
- Reporte en Markdown que alimenta la plantilla de `docs/vehiculos.md`.

Fuera de alcance: captura pasiva TWAI (M4.4), sincronizar capturas con el teléfono y
enviar solicitudes nuevas al vehículo. La captura solo observa.

Sería un fracaso que la captura detuviera la telemetría, llenara la tarjeta, ralentizara
las solicitudes o publicara un VIN.

## Enfoques

| Enfoque | A favor | En contra |
| --- | --- | --- |
| **Envolver `exchange` del ELM327 (elegido)** | Ve comandos AT, cabeceras y respuestas parciales; sirve en ESP32 y Linux sin tocar el adaptador | Solo cubre el ELM327 |
| Envolver `obd_transport_t` | Sirve para cualquier adaptador | Pierde los AT y las cabeceras, justo lo que hace falta para diagnosticar |

## Diseño

- **Registro:** una línea JSON por intercambio con `uptime_ms` (al enviar), `latency_ms`, `tx`,
  `rx` y `status`. `latency_ms` se agrega a los campos del issue: sin él no hay latencias.
- **Activación:** `CAPTURE on|off` en la consola, apagado por defecto y guardado en NVS; en
  Linux, `--capture <archivo>`.
- **Archivo:** `capture-<trip>.jsonl`. El ID es el del próximo viaje, reservado desde la
  conexión, porque los PIDs, el protocolo y el VIN se leen antes de la primera muestra. En v2,
  que no tiene viajes, se usa el mismo formato de ID.
- **Límites:** 4 MB por archivo y 64 MB en total. Al llenarse se borran las capturas más
  antiguas, nunca la telemetría.
- **No graba** en reposo (solo habría `ATRV` cada 10 s) ni en modo simulado (no hay ELM327).
- **Escritura:** en un búfer que se vuelca una vez por ciclo. Un fallo de la captura suspende
  solo la captura.
- **Reporte:** `tools/capture_report.py`: PIDs soportados, latencias, tasa de `NO DATA` y errores.
- **Privacidad:** la captura contiene el VIN (`session-v1` ya lo guarda en la misma tarjeta); el
  reporte solo dice si está disponible.

## A criterio de quien construye

Nombres de funciones, tamaño del búfer, numeración de las partes y formato exacto del reporte.

## Verificación

Pruebas en C y Python en la PC, con sanitizers. ESP-IDF no está instalado en el equipo de
desarrollo: el firmware lo compila el CI. Falta probarlo en el ESP32 con microSD y en el Aveo.
