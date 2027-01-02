# DriveCore

*Intelligence behind every drive.*

DriveCore es un proyecto de código abierto para telemetría, diagnóstico y geolocalización vehicular. El dispositivo está diseñado para adquirir y almacenar datos durante la conducción sin Internet ni un teléfono conectado, y sincronizarlos después con la aplicación móvil. La primera prueba de concepto tiene como vehículo objetivo el Chevrolet Aveo Family 2014.

La demo actual genera respuestas OBD-II ficticias, decodifica RPM, velocidad y temperatura del refrigerante, y publica las muestras en JSON por línea. El alcance, la arquitectura preliminar y las cinco fases están en la [especificación de producto](docs/producto.md).

## Probar sin hardware

Con Make, CMake 3.20 o posterior y un compilador de C, ejecuta desde la raíz:

```sh
make -s simulate
```

La demo imprime 20 muestras de un recorrido reproducible. Con Python 3, `make test` verifica la decodificación, el rechazo de respuestas incompletas o incorrectas y las 20 muestras de extremo a extremo.

```json
{"version":1,"source":"simulated","sequence":0,"rpm":800.00,"speed_kmh":0,"coolant_c":70}
```

El [contrato JSON](contracts/telemetry-v1.schema.json) identifica la fuente de cada muestra. La secuencia comienza en cero al arrancar y cuenta las muestras dentro de esa ejecución.

## Pruebas de contratos y sincronización

Con Python 3.12 o posterior y Node.js 24 o posterior:

```sh
python -m pip install -r tests/requirements.txt
make test test-contracts test-mobile PYTHON=python
```

Si el sistema no deja instalar paquetes con pip (Arch, Debian), con [uv](https://docs.astral.sh/uv/):

```sh
make test test-contracts test-mobile PYTHON="uv run --with-requirements tests/requirements.txt python3"
```

La validación de contratos comprueba la telemetría v1, v2 y v3 y el estado v1 que generan
los serializadores C, además de los ejemplos de `tests/fixtures/`. El esquema SQLite se prueba
en memoria con claves foráneas activadas.

```sh
make -s simulate TELEMETRY_VERSION=3 > viaje.jsonl
```

El simulador v3 usa el ciclo del firmware y genera una cabecera `session-v1` seguida de 20
muestras con GNSS y DTC simulados. `TELEMETRY_VERSION=2` selecciona la salida v2 y `make simulate`+sin opciones emite v1.

## Con un adaptador ELM327 real

En Linux, con un adaptador ELM327 Bluetooth clásico (SPP) emparejado:

```sh
make live-rfcomm MAC=AA:BB:CC:DD:EE:FF SAMPLES=10
```

La herramienta usa el mismo código que el firmware: política de servicios, limitador de cadencia,
reconexión con espera creciente, reposo con motor apagado y telemetría v2 con el voltaje del
conector (`ATRV`). La primera
conexión busca el protocolo (`ATSP0`); el detectado se guarda por VIN en `build/host/protocols.txt`
y las siguientes conexiones lo prueban primero. Ese archivo contiene el VIN, que es dato personal:
no lo compartas.

### En el ESP32 con ESP-IDF

Activa ESP-IDF v5.5.4 y carga el firmware de producto en un ESP32 con Bluetooth Clásico.

```sh
cd firmware
idf.py set-target esp32
idf.py -p /dev/ttyUSB0 flash monitor
```

En la consola serie a 115200 baudios, envía `MAC AA:BB:CC:DD:EE:FF` con la dirección del
ELM327 SPP. El ESP32 guarda la dirección y reinicia. `STATUS` muestra el modo, el enlace
y el estado de la microSD. Envía `SIM` para borrar la MAC y volver a la simulación.
`BT_SLEEP on` desconecta el enlace SPP durante el reposo para permitir el *light sleep*.
`BT_SLEEP off` conserva el enlace Bluetooth en reposo y es la opción por defecto.
El firmware emite v2 por defecto. `TELEMETRY 3` guarda v3 en NVS y reinicia. `TELEMETRY 2`
restablece v2. `STATUS` muestra la versión activa en `telemetry` y la guardada en `telemetry_config`.
Si el arranque de v3 falla, la captura sigue en v2 y la consola queda disponible.

Conecta la microSD FAT32 por SPI con GPIO 5 (CS), 18 (SCK), 19 (MISO) y 23 (MOSI). El firmware
limita el bus a 5 MHz, la frecuencia validada con el módulo HW-125. La v2 se añade a
`/telemetry.jsonl`. La v3 crea un archivo `/<trip_id>.jsonl` por viaje, con la sesión
en la primera línea. En v3 la sesión puede contener el VIN del vehículo. Ambas versiones se
emiten también por UART. Si falla el montaje o la escritura, la captura sigue por UART.
Después de corregir el problema o reinsertar la tarjeta, reinicia el ESP32 para reanudar el registro.

El receptor GNSS (ATGM336H, 9600 baudios) se conecta con VCC a 3,3 V, GND a GND y su **TX al
GPIO 16** (RX del UART2). El firmware no le envía nada, así que su RX queda sin conectar. En los
módulos ESP32 con PSRAM el GPIO 16 está ocupado: compruébalo en tu placa. Con un vehículo real,
la posición va en la telemetría v2 y v3, y deja de publicarse a los 5 s de perder la señal o el
módulo. `STATUS` muestra `gnss=no_data` (no llega ninguna sentencia válida: cableado o velocidad),
`no_fix` (llegan, pero sin posición) o `fix`. Con `SIM` la posición publicada es simulada, aunque
`STATUS` siga informando la del receptor. El módulo es opcional.

### Modo captura

Guarda cada intercambio con el ELM327 (qué se pidió, qué respondió y cuánto tardó) para validar
un vehículo. Está apagado por defecto.

- **ESP32:** `CAPTURE on` en la consola lo activa sin reiniciar y lo deja guardado en NVS;
  `CAPTURE off` lo apaga. Escribe `/capture-<viaje>.jsonl` en la microSD, en partes de hasta
  4 MB y 64 MB en total: después borra las capturas más antiguas, nunca la telemetría. `STATUS`
  muestra `capture=on`, `off`, `error` (sin microSD o sin espacio) o `sim` (no hay ELM327).
- **Linux:** `make live-rfcomm MAC=AA:BB:CC:DD:EE:FF CAPTURE=build/host/capture-aveo.jsonl`. El
  archivo no debe existir.

No graba en reposo. La captura contiene el VIN, que es dato personal: no la compartas. El resumen
no lo incluye:

```sh
python3 tools/capture_report.py capture-<viaje>.jsonl
```

Para leer la tarjeta directamente, abre una terminal en la carpeta donde está montada y ejecuta
`capture_report.py` mediante su ruta absoluta dentro del repositorio.

### Puente de banco por USB

El arnés permite probar `obd_client` en una placa ESP8266 o ESP32 por USB. La PC reenvía los
bytes al adaptador. Los pines de la pantalla, el buzzer y el potenciómetro de silencio están
en `firmware/targets/arduino/hal_*.cpp`.

```sh
make bridge-upload                                  # BRIDGE_FQBN=esp8266:esp8266:nodemcuv2 PORT=/dev/ttyUSB0
python3 tools/elm327_bridge.py --mac AA:BB:CC:DD:EE:FF
python3 tools/elm327_bridge.py --fake --fake-off-after 30 --fake-on-after 120   # sin vehículo
```

Los registros (`build/host/bridge.log` y `bridge.jsonl`) contienen el VIN. Lo que se probó en
cada sesión en el vehículo está en [`docs/bitacora/`](docs/bitacora/README.md).

## Simular un ESP32 en el navegador

```sh
make wokwi-sketch
```

El proyecto Arduino queda en `build/host/drivecore/`, con una unidad de compilación por
archivo C. Abre la [plantilla ESP32 de Wokwi](https://wokwi.com/projects/new/esp32),
copia `drivecore.ino` a `sketch.ino` y añade los archivos `.c`, `.cpp` y `.h` en pestañas con sus nombres originales.
Copia `diagram.json` y agrega las librerías de `libraries.txt` desde el Library Manager.
Al pulsar ▶, el monitor serie emite JSONL `telemetry-v2`, la pantalla OLED muestra el estado, el protocolo y las alertas,
la microSD registra `/telemetry.jsonl` y el buzzer avisa cuando hay una alerta con audio activo.
El segundo interruptor simula la llave. Al bajarlo la ECU deja de responder, la OLED muestra
`APAGADO?` y, unos 30 s después, `REPOSO`. Al subirlo vuelve a leer en el siguiente sondeo de voltaje.
También puedes compilar el mismo sketch con Arduino CLI si tienes instalado el core ESP32 y las librerías.

```sh
arduino-cli compile --fqbn esp32:esp32:esp32 build/host/drivecore
```

Para el firmware nativo, activa ESP-IDF v5.5.4 y ejecuta:

```sh
cd firmware
idf.py set-target esp32
idf.py build
```

Abre `firmware/` como carpeta de trabajo en VS Code y ejecuta **Wokwi: Start Simulator**, o ejecuta
`wokwi-cli .` desde ese directorio con el CLI configurado. Wokwi usa el manifiesto, las imágenes de
flash y el ELF generados por el build. El firmware nativo usa el mismo cliente y adaptador
simulado que el arnés Arduino, emite `telemetry-v2` por defecto y apaga la OLED al
entrar en reposo. El GPIO 27 controla la llave simulada.
Para cargarlo en la [plantilla web de firmware personalizado](https://wokwi.com/projects/345965837035766355),
genera `build/uf2.bin` con `idf.py uf2` y selecciona **Upload Firmware and Start Simulation…**.
[Guía de Wokwi para ESP-IDF](https://docs.wokwi.com/vscode/esp-idf).

## Monorepo

| Ruta | Contenido |
| --- | --- |
| `firmware/` | ESP-IDF, FreeRTOS, simulador OBD-II y configuración Wokwi ([estructura](#estructura-del-firmware)) |
| `contracts/` | Formato de la telemetría |
| `vehicle-db/` | [Catálogo de parámetros](vehicle-db/README.md): consultas (PID/DID) y señales difundidas, validado contra `docs/seguridad.md` |
| `tests/` | Pruebas que se ejecutan en el computador |
| `mobile/` | Espacio para la app React Native |
| `hardware/` | Espacio para esquemáticos y PCB |
| `enclosure/` | Espacio para los modelos de carcasa |
| `docs/` | [Validación en banco](docs/validacion.md), [visión](docs/vision.md), [seguridad](docs/seguridad.md), [vehículos](docs/vehiculos.md), [contrato v3](docs/contrato-v3.md) y [roadmap con issues](docs/roadmap.md) |

### Estructura del firmware

```text
firmware/
  main/            arranque, transporte Bluetooth SPP y HAL nativos de ESP-IDF
  components/
    obd/           protocolo OBD, política de servicios, cadencia y DTC
    elm327/        adaptador ELM327: comandos, sesión y flujo de bytes
    telemetry/     muestras, GNSS, alertas y sincronización
    device/        ciclo del dispositivo: cliente OBD, reposo y protocolos aprendidos
  targets/         sketches de Wokwi y de banco, y su HAL de Arduino
```

- Cada componente publica sus cabeceras en `include/` y declara en su `CMakeLists.txt` de cuáles
  depende: `obd` de ninguno, `elm327` y `telemetry` de `obd`, y `device` de `obd` y `telemetry`. Incluir
  otro sin declararlo, o crear un ciclo, hace fallar `make test`.
- El ciclo usa `vehicle_adapter_t` para conectar y tomar muestras. El firmware de producto, el
  puente de banco y la herramienta RFCOMM pueden usar el adaptador ELM327. Los modos de
  simulación de ESP-IDF y Arduino usan el mismo adaptador simulado.
- Un módulo nuevo va en un componente existente: basta con agregar el `.c` y el `.h`. Las pruebas
  son los archivos `tests/*_test.c` (las que usan `elm327` lo enlazan en `tests/CMakeLists.txt`).
- Un componente nuevo solo se justifica si depende de otro hardware o se puede reemplazar entero;
  se agrega a la lista de `tests/CMakeLists.txt`.
- Los nombres de archivo no se repiten: los sketches copian todos los componentes a una carpeta.

## Contribución y versiones

Revisa [CONTRIBUTING.md](CONTRIBUTING.md) para el flujo de ramas, Conventional Commits, validaciones de CI y cortes de versión, y [CHANGELOG.md](CHANGELOG.md) para el historial de cambios.

Licencia [MIT](LICENSE).
