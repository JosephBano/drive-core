# DriveCore — Intelligent Vehicle Telemetry Platform

DriveCore busca evolucionar de una prueba de concepto a un producto comercial de telemetría, diagnóstico y monitoreo vehicular. El dispositivo adquiere datos de la ECU por OBD-II, los complementa con posicionamiento GNSS, procesa eventos y conserva registros locales. La aplicación móvil sincroniza los datos cuando se conecta al dispositivo.

El funcionamiento durante la conducción es autónomo, incluso sin Internet ni un teléfono conectado. El prototipo se plantea sin modificar el cableado original del vehículo.

A largo plazo, DriveCore apunta a ser una plataforma de código abierto para adquirir, interpretar, almacenar y analizar datos automotrices, con compatibilidad multivehículo mediante protocolos estandarizados y perfiles extensibles por fabricante, siempre en solo lectura. Ver [visión](vision.md), [límites de seguridad](seguridad.md), [vehículos de validación](vehiculos.md), [propuesta de contrato v3](contrato-v3.md) y el [roadmap técnico](roadmap.md) con sus issues.

## Capacidades previstas

| Capacidad | Alcance |
| --- | --- |
| Telemetría | RPM, velocidad del vehículo, temperatura, voltaje, carga del motor y otros parámetros disponibles en la ECU. |
| Diagnóstico | Lectura de códigos de avería (DTC) y registro histórico. |
| Geolocalización | Posición, velocidad GNSS, altitud, distancia y recorridos. |
| Almacenamiento autónomo | Registros persistentes en microSD y recuperación ante apagados inesperados. |
| Procesamiento y alertas | Estadísticas, indicadores, detección de anomalías y avisos por OLED y buzzer. |
| Sincronización móvil | Transferencia del historial y consulta en tiempo real mediante conexión local. |
| Mantenimiento preventivo | Identificación de posibles problemas a partir de tendencias históricas. |

La propuesta reúne diagnóstico, geolocalización, telemetría continua e historial autónomo en una misma plataforma. El propietario puede consultar y conservar sus datos sin una suscripción obligatoria.

## Arquitectura preliminar

```mermaid
flowchart TD
    ECU["ECU del vehículo"] -->|OBD-II| Adapter["Vgate iCar Pro"]
    Adapter -->|Bluetooth| Device["DriveCore Device<br/>ESP32 · ESP-IDF · FreeRTOS"]
    GNSS["GNSS ATGM336H"] -->|UART| Device
    Device --> SD["microSD · persistencia"]
    Device --> OLED["OLED · estado y alertas"]
    Device --> Buzzer["Buzzer · advertencias"]
    Device <-->|Wi-Fi / BLE| Mobile["DriveCore Mobile<br/>Historial · mapas · estadísticas · diagnóstico<br/>SQLite"]
    Mobile <-.-> Cloud["DriveCore Cloud<br/>Futuro y opcional"]
```

| Capa | Tecnología propuesta |
| --- | --- |
| Dispositivo | ESP32-WROOM-32D, C/C++, ESP-IDF y FreeRTOS |
| Diagnóstico | Vgate iCar Pro y OBD-II / SAE J1979 |
| Posicionamiento | ATGM336H por UART |
| Persistencia y alertas | microSD con FAT32, OLED I²C de 128 × 64 y buzzer |
| Comunicación local | Bluetooth y Wi-Fi. REST y WebSocket como interfaces candidatas sobre IP. |
| Aplicación móvil | React Native, TypeScript, SQLite y MapLibre |
| Electrónica propia | KiCad |
| Infraestructura futura | NestJS, PostgreSQL y PostGIS |

La selección de componentes y protocolos es provisional. Antes de comprar el adaptador, hay que confirmar la variante del Vgate iCar Pro (recomendado **BLE 4.0** con soporte **ISO 14230-4 KWP2000**) y su transporte para implementar el cliente correspondiente en el ESP32. En pruebas de referencia con un escáner Autel MaxiCheck MX900 se confirmó que el **Chevrolet Aveo Family 2014** responde por **EOBD sobre ISO 14230-4 (KWP2000)** (K-Line, pin 7 del OBD-II).

## Principios de diseño

- **Autonomía y privacidad.** Adquirir y conservar datos localmente y mantener su control en manos del propietario.
- **Seguridad e integridad.** Limitar la primera integración OBD-II a consultas de lectura, validar la protección eléctrica y comprobar la recuperación de registros tras cortes de energía.
- **Modularidad y portabilidad.** Mantener independientes la adquisición, el procesamiento, el almacenamiento y la sincronización para incorporar otros componentes o transportes.
- **Interoperabilidad y eficiencia.** Validar progresivamente la compatibilidad por vehículo y medir el consumo y los recursos del microcontrolador.

## Roadmap

| Fase | Objetivo |
| --- | --- |
| 1. Prueba de concepto | Validar OBD-II en el Chevrolet Aveo Family 2014 e integrar GNSS, OLED y microSD. |
| 2. MVP | Estabilizar el firmware y desarrollar la app, la sincronización de viajes, las estadísticas y las notificaciones. |
| 3. Hardware propio | Diseñar la PCB y sus protecciones automotrices e integrar los módulos para reducir progresivamente la dependencia del Vgate. |
| 4. Ecosistema conectado | Incorporar conectividad 4G, rastreo remoto, infraestructura opcional en la nube, gestión de múltiples vehículos y análisis avanzado. |
| 5. Producto comercial | Industrializar el dispositivo, completar las certificaciones aplicables e incorporar actualizaciones OTA seguras y fabricación en serie. |

## Decisión de firmware único

**`firmware/main/main.c` (ESP-IDF + FreeRTOS) es el único punto de entrada del firmware de producto de DriveCore.** Ejecuta `obd_client` sobre Bluetooth Clásico SPP con `elm327_stream` y emite las muestras como JSONL por UART. Usa `power_ctrl` para gestionar el reposo y HAL nativos en C para la OLED I²C, el registro de las muestras en microSD FATFS y el buzzer LEDC con control de silencio.

Los sketches Arduino de `firmware/targets/` (`wokwi` y `bench`) quedan como **arneses de demostración y de banco**. Reutilizan `obd_client`. La lógica de aplicación se desarrolla en los componentes compartidos y en el firmware de producto. En Wokwi, ESP-IDF y el arnés Arduino alimentan el cliente con el mismo adaptador simulado.

## Estado actual

El proyecto cuenta con el firmware nativo en ESP-IDF v5.5.4 compilando para ESP32 con cliente Bluetooth Clásico SPP, gestión de energía (DFS y *light sleep*), OLED SSD1306, microSD FATFS y buzzer LEDC; el catálogo de parámetros en `vehicle-db/` con generación de tabla C y descubrimiento de PIDs; los esquemas de contrato v1, v2 y v3 validados automáticamente; y la base offline-first de `mobile/`. La [guía de validación](validacion.md) y la [bitácora](bitacora/README.md) documentan las pruebas en banco y en el Aveo 2014.
