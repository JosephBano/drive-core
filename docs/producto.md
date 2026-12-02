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

## Estado actual

El diseño está en fase de prueba de concepto. El repositorio contiene una demo que simula respuestas del servicio OBD-II `01` para RPM, velocidad y temperatura del refrigerante, y emite muestras JSONL mediante el decodificador del firmware. Las pruebas locales validan esas muestras, el sketch Arduino compila para ESP32 y la simulación en Wokwi quedó validada emitiendo telemetría continua por el monitor serie.

El prototipo en Wokwi incorpora además la primera integración de periféricos de Fase 1: pantalla OLED I²C de 128 × 64, registro JSONL en microSD y alertas sonoras por buzzer. Están pendientes la compilación de la variante ESP-IDF, la integración del módulo GNSS y las pruebas físicas de comunicación, parámetros disponibles, estabilidad eléctrica y persistencia ante cortes de energía. La [guía de validación](validacion.md) describe el paso de la simulación al banco y al Aveo.
