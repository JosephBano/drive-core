# Vehículos de validación

DriveCore se valida **un vehículo a la vez**, sin intervenir el cableado y sin interrumpir el uso normal del vehículo. Cada vehículo pasa por las mismas etapas y termina con un reporte. Ningún vehículo se declara compatible sin ese reporte.

## Matriz

| Orden | Vehículo | Protocolo esperado | Verificado | Qué aporta a DriveCore |
| --- | --- | --- | --- | --- |
| 1 | Chevrolet Aveo Family 2014 (propio) | EOBD · ISO 14230-4 KWP2000 · línea K (pin 7) | **Sí** (Autel MX900) | Línea base. Validación de la PoC, la línea K y la cadencia |
| 2 | Nissan Tiida 1.6 2011 | Probable ISO 15765-4 CAN (11 bits, 500 kbps). Podría ser KWP según el mercado | No | Primer vehículo CAN. Mejor candidato para probar la escucha pasiva (era previa a los secure gateways) |
| 3 | Kia Picanto 2022 | ISO 15765-4 CAN. Posible gateway en el puerto | No | Vehículo moderno. Perfil Hyundai/Kia con lecturas `0x22`. Comprueba qué deja pasar el gateway |
| 4 | Toyota RAV4 2022 4x2 | ISO 15765-4 CAN. Gateway en el puerto probable | No | Vehículo moderno con parámetros ampliados Toyota (`21`/`22`). Referencia para OBD sobre UDS y longevidad |
| 5 | Daewoo Racer 1.5 1997 | **Probablemente anterior a OBD-II**: GM ALDL/OBD-I (conector de 12 pines, 160 u 8192 baudios) o carburado | No | Caso límite. Modo solo GNSS y, si es viable, un lector ALDL de solo lectura |

Los protocolos "esperados" son hipótesis. Se confirman con `ATDPN`, con un escáner de referencia o mirando qué pines del conector están poblados: 6/14 indica CAN, 7 indica línea K y 2/10 indica J1850.

### Notas por vehículo

**Aveo 2014.** No tiene gateway: el puerto llega directo a la ECU por línea K. En el ELM327, `ATSP5` (fast init) reduce el tiempo de conexión frente a `ATSP0`. Para la PCB propia hace falta un transceptor de línea K (L9637D o MC33290).

Observado con DriveCore el 2026-12-07 (ELM327 v2.3 por Bluetooth, motor en ralentí):

- `01 00` → `41 00 BE 3E B8 11`; `09 00` → `49 00 01 FC 00 00 00` (infotypes 01–06).
- `03` y `07` responden `43`/`47` con relleno `00`: sin DTC almacenados ni pendientes. `0A` responde `7F 0A 11`: no implementa DTC permanentes.
- Un PID no soportado (`01 A6`, odómetro) devuelve la respuesta negativa `7F 01 12`.
- `ATDPN` → `A5`: ISO 14230-4 KWP *fast init*, detectado con `ATSP0` (la primera solicitud tardó 5,1 s).
- `09 02` devuelve el VIN en formato de línea K: cinco mensajes `49 02 01`…`05` de 4 bytes, con `00 00 00` de relleno al inicio. (El VIN no se publica en este repositorio: es dato personal.)
- Al despertar, el adaptador respondió una vez `?` a `ATZ`; el siguiente intento inicializó bien.
- Con `ATSP0`, la primera solicitud tarda más de 5 s (búsqueda de protocolo y *init* de KWP). Con el protocolo aprendido (`ATSPA5`, M0.5) tarda 0,8 s; de la conexión hasta tener muestra, protocolo y VIN, 6,7 s frente a 2,3 s.
- Con el motor en ralentí, `ATRV` marca 12,2–12,3 V con cargas encendidas.
- Motor apagado con el contacto puesto: la ECU sigue respondiendo (RPM 0, velocidad 0, refrigerante subiendo de 93 a 97 °C sin ventilación) y `ATRV` marca 11,3 V. DriveCore pasó a sospecha con la primera muestra y a reposo a los 30 s; desde ahí solo envió `ATRV` cada 10 s (M0.6).
- `ATRV` en reposo, cada 10 s: 11,3 V con el contacto puesto; 11,5 V al quitar la llave (sube 0,2 V en 20 s); al arrancar, 12,0 V y luego 12,4–12,6 V en ralentí; al apagar, 12,2 → 11,8 V. Con la batería baja el alternador no llegó a 13,2 V, así que el umbral absoluto no despertó a DriveCore: hace falta detectar la subida.
- Llave quitada: si la sesión KWP no estaba iniciada, `010C` busca protocolo durante 7,3 s y responde `UNABLE TO CONNECT`; con la sesión ya iniciada responde `NO DATA` en 0,33 s. Ambos cuentan como silencio OBD.
- Ciclo completo con DriveCore (M0.6): en reposo a 11,7 V, el arranque subió a 12,5 V en 10 s y lo despertó (primera muestra 2 s después, con `ATSPA5`); al apagar el motor pasó a sospecha con RPM 0 y, tras quitar la llave, a reposo.
- `ATRV` con el motor en ralentí bajó de 13,1 V a 11,9–12,0 V al encender el desempañador trasero, las luces bajas y la luz de lectura: en ralentí el alternador no cubre esas cargas. El voltaje por sí solo no indica motor apagado (M0.6): hay que combinarlo con la falta de respuesta OBD o RPM = 0.

Observado el 2026-12-09 ([bitácora](bitacora/2026-12-09-aveo-esp8266.md)), con el cliente del firmware en un ESP8266:

- Batería probada en taller el 2026-12-03: salud 100 %, 385 CCA (nominal 365 A), carga 38 % (12,23 V), "BUENO, RECARGA".
- Con el motor en marcha, `ATRV` 12,0–12,8 V en ralentí y 12,3–12,5 V a 1300–2500 RPM: la carga no sube con las RPM. Pendiente medir el sistema de carga en los bornes.
- Si el adaptador se desconecta más de 30 s con el motor en marcha, DriveCore entra en reposo; al volver, con estos voltajes, no hay subida que lo despierte. Por eso, en reposo, si el voltaje vuelve tras un corte se consulta RPM una vez.

Observado el 2026-12-10 ([bitácora](bitacora/2026-12-10-aveo-pids.md)):

- PIDs soportados: `01`, `03`–`07`, `0B`–`0F`, `11`, `13`–`15`, `1C`, `21` y `22` (`01 00` → `BE 3E B8 11`, `01 20` → `C0 00 00 00`), todos en la ECU `11`. Los 18 responden, a unos 0,33 s cada uno.

**Tiida 2011.** Si confirma CAN, es el primer vehículo donde probar: TWAI más un transceptor SN65HVD230 en modo listen-only, una captura de 30 segundos y su decodificación con cantools. Si el puerto muestra tráfico difundido, es candidato para evaluar DBC de OpenDBC.

**Picanto 2022.** La lectura legislada debe funcionar a través del gateway. OpenDBC tiene DBC genéricos de Hyundai/Kia, pero el tráfico difundido probablemente no llegue al puerto OBD, así que la captura lo confirma o lo descarta. Los parámetros ampliados se buscarían con `0x22` hacia direcciones físicas (ECU de motor en `7E0`/`7E8`).

**RAV4 2022.** Toyota usa el servicio `21`/`22` para datos ampliados (ECU de motor en `7E0`). OpenDBC tiene DBC de la RAV4 de esta generación, pero esas señales viven en buses detrás del gateway, no en el puerto OBD. Una versión híbrida tendría además datos de la batería, aunque la 4x2 de este plan es de combustión.

**Racer 1997.** Primero hay que identificar el sistema: si es inyección o carburador, y el conector de diagnóstico bajo el tablero o en el compartimiento del motor. Si es GM ALDL de 8192 baudios, el flujo de datos es de solo lectura y viable con el UART del ESP32 y adaptación de nivel. Si es carburado o ALDL de 160 baudios, DriveCore funciona en **modo solo GNSS** (recorridos, velocidad, distancia), lo cual ya es útil y demuestra la degradación controlada.

## Etapas por vehículo

Cada vehículo pasa por estas etapas en orden. No se avanza si la anterior falla.

1. **Identificación.** Año, motor, mercado, ubicación del conector, pines poblados y protocolo detectado.
2. **Lectura legislada estacionado.** Motor en ralentí: VIN (si existe), PIDs soportados, RPM, velocidad 0 y refrigerante, comparados con un escáner de referencia.
3. **DTC.** Lectura de los servicios 03/07/0A, comparada con el escáner. **Nunca** se borran.
4. **Recorrido corto.** De 10 a 15 minutos con GNSS: estabilidad de la conexión, cadencia real, pérdidas y comportamiento al apagar el motor (que deje de consultar).
5. **Captura pasiva** (solo CAN). 30 segundos en listen-only en el puerto para saber si hay tráfico difundido.
6. **Parámetros ampliados** (M4). Solo lecturas de perfiles verificados, comparadas con un valor conocido.
7. **Reporte.**

## Plantilla de reporte

1. Activar el modo captura antes de conectar: `CAPTURE on` en la consola del ESP32, o `CAPTURE=build/host/capture-aveo.jsonl` en `make live-rfcomm`.
2. Copiar los archivos `capture-<viaje>.jsonl` de la microSD, fuera del repositorio: **contienen el VIN**.
3. Desde la carpeta de las capturas, invocar el script por su ruta absoluta. Conserva el orden
   de los archivos si hay varias partes.

   ```sh
   python3 /ruta/drive-core/tools/capture_report.py capture-<viaje>.jsonl capture-<viaje>-002.jsonl > reporte.md
   ```

   La salida no incluye el VIN y trae las secciones `Captura`, `Identificación`, `PIDs soportados`, `Solicitudes` y `Calidad`.
4. Guardar como `docs/vehiculos/<marca>-<modelo>-<año>.md`, con esas secciones donde indica la plantilla:

```markdown
# <Marca> <Modelo> <Motor> <Año>

- Fecha de prueba:
- Firmware (commit):
- Adaptador / transporte:
- Escáner de referencia:

## Vehículo
- Mercado / país:
- Conector y pines poblados:
- Gateway observado: sí / no / desconocido

<salida de capture_report.py, estacionado: Captura, Identificación, PIDs soportados,
Solicitudes y Calidad>

## Comparación con el escáner
| Parámetro | DriveCore | Escáner | Diferencia |
| --- | --- | --- | --- |

## DTC
<servicios 03/07/0A>

## Recorrido
- Duración / distancia:
- Cadencia real (muestras/s): <`Muestras de RPM`, del reporte de la captura del recorrido>
- Solicitudes sin respuesta: <`NO DATA` y `no_response`, del mismo reporte>
- Deja de consultar al apagar el motor: sí / no

## Captura pasiva (CAN)
- Tramas/s observadas:
- IDs únicos:
- Archivo de captura:

## Conclusión
Compatible / parcial / no compatible, y por qué.
```

## Cómo se agrega un vehículo nuevo

1. Agregar una fila a la matriz con el protocolo esperado.
2. Recorrer las etapas y escribir el reporte.
3. Si hay parámetros ampliados verificados, agregar su perfil en `vehicle-db/profiles/<marca>/`.
