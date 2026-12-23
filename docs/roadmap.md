# Roadmap técnico

Secuencia de trabajo para retomar el proyecto sin perderse. Cada fila es un issue de GitHub. El código `[Mx.y]` en su título indica el orden. Toma el primer issue abierto cuyas dependencias estén cerradas y que no esté diferido.

Contexto: [visión](vision.md) · [seguridad](seguridad.md) · [vehículos](vehiculos.md) · [contrato v3](contrato-v3.md) · [producto](producto.md)

## Cómo retomar

1. Abre [los milestones](https://github.com/JosephBano/drive-core/milestones) y elige el más bajo con issues abiertos que puedan avanzar.
2. Dentro de él, toma el issue de menor código cuyas dependencias ("Depende de") estén cerradas.
3. Al cerrarlo, marca su casilla aquí.

## M0 · Fundamentos de diagnóstico seguro

Da a `telemetry-v2` un productor real y deja la seguridad en el código.

| | Orden | Issue | Depende de |
| --- | --- | --- | --- |
| [x] | M0.1 | [#5](https://github.com/JosephBano/drive-core/issues/5) Lista de servicios permitidos en el transporte | — |
| [x] | M0.2 | [#6](https://github.com/JosephBano/drive-core/issues/6) Transporte por servicio, no solo modo 01 (continúa #2) | #5 |
| [x] | M0.3 | [#7](https://github.com/JosephBano/drive-core/issues/7) Productor v2: DTC 03/07/0A | #6 |
| [x] | M0.4 | [#8](https://github.com/JosephBano/drive-core/issues/8) VIN (09) y protocolo detectado (ATDPN) | #6 |
| [x] | M0.5 | [#9](https://github.com/JosephBano/drive-core/issues/9) ELM327: protocolo configurable, ATRV, cadencia | #6 |
| [ ] | M0.6 | [#10](https://github.com/JosephBano/drive-core/issues/10) Reposo con motor apagado (medición de corriente diferida) | #9 |

La medición de corriente en banco del #10 se retomará cuando haya equipo disponible. La validación
del Aveo puede avanzar y conserva la comprobación de que DriveCore deja de consultar al apagar el motor.

## M1 · Catálogo de parámetros

| | Orden | Issue | Depende de |
| --- | --- | --- | --- |
| [x] | M1.1 | [#11](https://github.com/JosephBano/drive-core/issues/11) Formato de definiciones en `vehicle-db/` | #5 |
| [x] | M1.2 | [#12](https://github.com/JosephBano/drive-core/issues/12) Tabla C generada; adiós al `switch` | #11 |
| [x] | M1.3 | [#13](https://github.com/JosephBano/drive-core/issues/13) Descubrimiento de PIDs soportados | #12, #8 |
| [x] | M1.4 | [#14](https://github.com/JosephBano/drive-core/issues/14) Ampliar el catálogo J1979 | #12 |

## M2 · Contrato v3

| | Orden | Issue | Depende de |
| --- | --- | --- | --- |
| [x] | M2.1 | [#15](https://github.com/JosephBano/drive-core/issues/15) Esquemas `telemetry-v3` y `session-v1` | #11 |
| [x] | M2.2 | [#16](https://github.com/JosephBano/drive-core/issues/16) Serializador C de v3 | #15, #12 |
| [x] | M2.3 | [#17](https://github.com/JosephBano/drive-core/issues/17) Mobile compatible con v2 y v3 | #15 |

## M3 · Validación por vehículo

Un vehículo a la vez, en este orden. Las etapas y la plantilla de reporte están en [vehiculos.md](vehiculos.md).

| | Orden | Issue | Depende de |
| --- | --- | --- | --- |
| [x] | M3.0 | [#18](https://github.com/JosephBano/drive-core/issues/18) Modo captura de intercambios crudos | #6 |
| [ ] | M3.1 | [#19](https://github.com/JosephBano/drive-core/issues/19) Chevrolet Aveo Family 2014 · KWP2000 | #7, #8, #18 |
| [ ] | M3.2 | [#20](https://github.com/JosephBano/drive-core/issues/20) Nissan Tiida 2011 · primer CAN | #19, #13 |
| [ ] | M3.3 | [#21](https://github.com/JosephBano/drive-core/issues/21) Kia Picanto 2022 · gateway | #20 |
| [ ] | M3.4 | [#22](https://github.com/JosephBano/drive-core/issues/22) Toyota RAV4 2022 | #21 |
| [ ] | M3.5 | [#23](https://github.com/JosephBano/drive-core/issues/23) Daewoo Racer 1997 · identificación y modo solo GNSS | #16 |

El Racer no depende de los otros vehículos: puede hacerse en cuanto exista v3.

## M4 · Vehículos modernos y longevidad

| | Orden | Issue | Depende de |
| --- | --- | --- | --- |
| [ ] | M4.1 | [#24](https://github.com/JosephBano/drive-core/issues/24) J1979-2 (OBD sobre UDS) | #13, #16 |
| [ ] | M4.2 | [#25](https://github.com/JosephBano/drive-core/issues/25) Parámetros ampliados y perfiles por fabricante | #12, #22 |
| [ ] | M4.3 | [#26](https://github.com/JosephBano/drive-core/issues/26) cantools + OpenDBC | #18, #20 |
| [ ] | M4.4 | [#27](https://github.com/JosephBano/drive-core/issues/27) Escucha pasiva TWAI listen-only | #18 |
| [ ] | M4.5 | [#28](https://github.com/JosephBano/drive-core/issues/28) Hardware multiprotocolo para la PCB | #22 |
| [ ] | M4.6 | [#29](https://github.com/JosephBano/drive-core/issues/29) Lector ALDL para el Racer (condicional) | #23 |

## M5 · Visión

| | Orden | Issue |
| --- | --- | --- |
| [ ] | M5.1 | [#30](https://github.com/JosephBano/drive-core/issues/30) Épica: módulos Live, Diagnostics, Trips, Health, VehicleDB, Lab |

## Deuda técnica de arquitectura

Salió de la auditoría del 2026-12-09. Se intercala con los milestones en el punto indicado, para que el crecimiento no quede atado al ELM327 ni a tres firmwares paralelos.

| | Issue | Cuándo | Depende de |
| --- | --- | --- | --- |
| [x] | [#33](https://github.com/JosephBano/drive-core/issues/33) Firmware en componentes de ESP-IDF con dependencias declaradas | Antes de M1.2 | — |
| [x] | [#32](https://github.com/JosephBano/drive-core/issues/32) Ciclo del dispositivo separado del adaptador ELM327 | Antes de M2.2; requisito de M4.4 y M4.6 | #33 |
| [x] | [#34](https://github.com/JosephBano/drive-core/issues/34) Un solo firmware de producto en ESP-IDF | Con el ESP32; antes de M3.1 | #10, #32 |

## Relación con las fases de producto

| Fase ([producto.md](producto.md)) | Milestones |
| --- | --- |
| 1. Prueba de concepto | M0, M3.1 |
| 2. MVP | M1, M2, M3.2–M3.5 |
| 3. Hardware propio | M4.4, M4.5 |
| 4. Ecosistema conectado | M4.1–M4.3, M4.6, M5 |

## Issues anteriores

Los issues de deuda técnica #1–#4 son anteriores a este roadmap. #1 y #2 quedaron cerrados (commits `ca1f948` y `72865b3`). #3 y #4 también parecen cubiertos por `72865b3`: compilación por unidades, ESP-IDF en la CI, pruebas de mobile y validación de esquemas.
