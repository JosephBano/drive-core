# DriveCore

*Intelligence behind every drive.*

DriveCore es un proyecto de código abierto para telemetría, diagnóstico y geolocalización vehicular. El dispositivo está diseñado para adquirir y almacenar datos durante la conducción sin Internet ni un teléfono conectado, y sincronizarlos después con la aplicación móvil. La primera prueba de concepto tiene como vehículo objetivo el Chevrolet Aveo Family 2014.

La demo actual genera respuestas OBD-II ficticias, decodifica RPM, velocidad y temperatura del refrigerante, y publica las muestras en JSON por línea. El alcance, la arquitectura preliminar y las cinco fases están en la [especificación de producto](docs/producto.md).

## Probar sin hardware

Con Make y un compilador de C, ejecuta desde la raíz:

```sh
make -s simulate
```

La demo imprime 20 muestras de un recorrido reproducible. Con Python 3, `make test` verifica la decodificación, el rechazo de respuestas incompletas o incorrectas y las 20 muestras de extremo a extremo.

```json
{"version":1,"source":"simulated","sequence":0,"rpm":800.00,"speed_kmh":0,"coolant_c":70}
```

El [contrato JSON](contracts/telemetry-v1.schema.json) identifica la fuente de cada muestra. La secuencia comienza en cero al arrancar y cuenta las muestras dentro de esa ejecución.

## Simular un ESP32 en el navegador

```sh
make wokwi-sketch
```

Abre la [plantilla ESP32 de Wokwi](https://wokwi.com/projects/new/esp32), pega `build/host/drivecore.ino` en `sketch.ino`, `firmware/diagram.json` en `diagram.json` y agrega las librerías de `firmware/libraries.txt` (`Adafruit GFX Library` y `Adafruit SSD1306`) en el Library Manager. Al pulsar ▶, el monitor serie emite una muestra JSONL por segundo, la pantalla OLED muestra RPM/velocidad/temperatura, la microSD registra `/telemetry.jsonl` y el buzzer emite alertas cuando RPM ≥ 2600 o temperatura ≥ 85 °C. El sketch se genera a partir del código C compartido con ESP-IDF. [Guía de simulación ESP32 de Wokwi](https://docs.wokwi.com/guides/esp32).

Para compilar el firmware nativo, activa el entorno de ESP-IDF y ejecuta:

```sh
cd firmware
idf.py set-target esp32
idf.py build
idf.py uf2
```

Desde la [plantilla para firmware personalizado](https://wokwi.com/projects/345965837035766355), pulsa F1 en el editor y elige **Upload Firmware and Start Simulation…**. Selecciona `firmware/build/uf2.bin`. El directorio `firmware/` también incluye la configuración para Wokwi CLI o VS Code. [Configuración Wokwi para ESP-IDF](https://docs.wokwi.com/vscode/project-config#esp-idf-support).

## Monorepo

| Ruta | Contenido |
| --- | --- |
| `firmware/` | ESP-IDF, FreeRTOS, simulador OBD-II y configuración Wokwi |
| `contracts/` | Formato de la telemetría |
| `tests/` | Pruebas que se ejecutan en el computador |
| `mobile/` | Espacio para la app React Native |
| `hardware/` | Espacio para esquemáticos y PCB |
| `enclosure/` | Espacio para los modelos de carcasa |
| `docs/` | [Alcance de la simulación y validación en banco](docs/validacion.md) |

Licencia [MIT](LICENSE).
