# Visión de DriveCore

*Intelligence behind every drive.*

## Definición

DriveCore es una plataforma de código abierto para la **adquisición, interpretación, almacenamiento y análisis de datos automotrices**. Opera de forma autónoma, sin Internet ni teléfono conectado, y busca compatibilidad multivehículo mediante protocolos de diagnóstico estandarizados, perfiles extensibles por fabricante y, cuando el vehículo lo permite, la escucha pasiva de su red.

DriveCore **lee**: nunca escribe, reprograma ni modifica los módulos del vehículo. La visión amplía el alcance del proyecto, pero no cambia la [especificación de producto](producto.md). Los límites concretos están en [seguridad.md](seguridad.md).

## Niveles de capacidad

| Nivel | Nombre | Qué incluye | Estado en DriveCore |
| --- | --- | --- | --- |
| 1 | Telemetría autónoma | RPM, velocidad, temperatura, GNSS, microSD, alertas y sincronización móvil | En curso (PoC) |
| 2 | Diagnóstico multivehículo | Detección de protocolo, DTC, VIN, descubrimiento de PIDs soportados y catálogo estándar | Planificado (M0–M1) |
| 3 | Diagnóstico ampliado por fabricante | Parámetros propietarios de **solo lectura** (servicios 21/22), perfiles por vehículo, OBD sobre UDS y escucha pasiva de CAN con DBC | Planificado (M4) |
| 4 | Ingeniería de ECU | Reprogramación, flasheo, seed-key, bypass de gateways, clonación de ECU/inmovilizador | **Descartado**. No forma parte de DriveCore. |

El nivel 4 no se pospone: está fuera del proyecto. Su motivo se explica en [seguridad.md](seguridad.md#fuera-de-alcance-permanente).

## Principios arquitectónicos

1. **Independencia entre hardware, protocolo y lógica.** La aplicación pide `engine.rpm` y no sabe si la respuesta llegó por línea K, CAN, OBD sobre UDS o una trama capturada. Cambiar de adaptador (ELM327 → STN2120 → transceptores propios) no debe tocar la lógica de telemetría.
2. **Parámetros definidos por datos.** Los parámetros se describen en archivos versionados (`vehicle-db/`), y el código C se genera a partir de ellos. Para añadir un parámetro se agrega una definición, sin escribir una función nueva.
3. **Seguridad por diseño, eléctrica y lógica.** La lista de servicios permitidos se aplica en el código, no por disciplina. El dispositivo respeta el reposo del vehículo, limita su cadencia y no inyecta tráfico.
4. **Contratos estables por identificador.** Desde el [contrato v3](contrato-v3.md), una muestra identifica cada valor por un ID estable (`vehicle.speed`), separado de la fuente que lo produjo. Así la plataforma sobrevive a los cambios de protocolo de los vehículos nuevos.
5. **Validación honesta por vehículo.** Ningún vehículo se declara compatible sin un reporte de prueba real ([vehiculos.md](vehiculos.md)).

## Longevidad: evitar que la herramienta se estanque

La lectura OBD-II legislada (SAE J1979, servicio 01) sigue siendo obligatoria en vehículos de combustión, así que la base no queda obsoleta. Lo que cambia en los vehículos nuevos es **cómo** se transporta y **qué** queda accesible:

| Cambio en la industria | Riesgo para DriveCore | Respuesta de diseño |
| --- | --- | --- |
| **SAE J1979-2 (OBD sobre UDS)**: los PIDs del servicio 01 pasan a leerse con el servicio UDS `0x22` y DIDs `F4xx`, y los DTC con `0x19` | Un firmware que solo hable el servicio 01 dejaría de leer vehículos nuevos | Fuente `j1979-2` en el catálogo: el mismo `engine.rpm` puede venir del PID `0C` o del DID `F40C` |
| **CAN FD** en arquitecturas nuevas | El TWAI del ESP32 clásico solo admite CAN 2.0 | Evaluar un controlador externo (p. ej. MCP2518FD) o un SoC con CAN FD en la PCB definitiva |
| **Gateways y secure gateways** | La escucha pasiva desde el puerto OBD no ve tráfico interno; las funciones de escritura quedan bloqueadas | La lectura legislada pasa el gateway por diseño. DriveCore no necesita (ni intentará) saltarlo |
| **DoIP / WWH-OBD** (ISO 13400 / ISO 27145) en algunos mercados | Transporte por Ethernet | Queda en observación. Con la abstracción de transporte, sería un adaptador más |
| **Vehículos eléctricos** | Pueden no tener PIDs de emisiones | Perfiles por fabricante con parámetros ampliados de lectura |

La protección contra el estancamiento consiste en **separar el qué (catálogo e IDs estables) del cómo (fuentes y transportes)**. Cada vehículo nuevo exige, como mucho, una fuente o un perfil nuevos, no reescribir la plataforma.

## OpenDBC y cantools

- **[OpenDBC](https://github.com/commaai/opendbc)** (MIT) contiene archivos DBC: definiciones de las señales que los módulos **difunden** por CAN (ángulo de volante, velocidad por rueda, pedales, puertas). Se leen **escuchando** el bus, sin consultar nada. Un DBC no es un catálogo de PIDs: son dos tipos de definición distintos, y `vehicle-db` los mantiene separados (`source: "can-broadcast"` frente a `j1979`/`enhanced`).
- **[cantools](https://github.com/cantools/cantools)** procesa DBC en Python: decodifica capturas (`candump`), valida definiciones y puede **generar código C** de empaquetado y desempaquetado a partir de un DBC. Encaja en dos lugares: las herramientas de análisis en el computador y la generación de decodificadores para el firmware.
- **Limitaciones:** solo sirven en vehículos CAN (el Aveo y el Racer no lo son), y en muchos vehículos recientes el puerto OBD está aislado por el gateway, así que el tráfico difundido no llega al conector. Cada vehículo se verifica con una captura de 30 segundos antes de invertir en sus DBC.

Otras referencias útiles: `python-OBD` (implementación de OBD-II), `udsoncan` (servicios UDS) y `can-utils` (análisis CAN en Linux).

## Módulos futuros

Son agrupaciones conceptuales para orientar la evolución, no aplicaciones separadas ni funcionalidades existentes.

| Módulo | Propósito | Se apoya en |
| --- | --- | --- |
| **DriveCore Live** | Instrumentación digital en tiempo real (OLED, app, pantallas Android del vehículo) | Contrato v3, WebSocket `/api/v1/live` |
| **DriveCore Diagnostics** | DTC estándar y ampliados, historial, VIN y estado de monitores | Servicios 03/07/09/0A, J1979-2 |
| **DriveCore Trips** | Recorridos GNSS, estadísticas, consumo estimado, hábitos de conducción | GNSS, microSD, sincronización |
| **DriveCore Health** | Alertas, tendencias y mantenimiento preventivo; a largo plazo, detección de anomalías | Historial continuo (ventaja frente a un escáner que solo se conecta ante una falla) |
| **DriveCore VehicleDB** | Catálogo comunitario y verificable de vehículos, protocolos y parámetros | `vehicle-db/`, reportes de validación |
| **DriveCore Lab** | Simulación, capturas, análisis en banco e ingeniería inversa **de solo lectura** de parámetros | Modo captura, cantools, OpenDBC |

El módulo con mayor potencial a largo plazo es **VehicleDB**: una base de conocimiento verificable convierte el dispositivo en una plataforma.

## Correcciones técnicas registradas

Las conversaciones de análisis (Gemini y Claude, noviembre de 2026) contenían imprecisiones. Las registro aquí para que no lleguen a una especificación:

| Afirmación | Corrección |
| --- | --- |
| "La lectura OBD-II es 100 % segura" | Una consulta mal implementada puede saturar el bus o impedir que los módulos entren en reposo |
| "Los modos 01–0A son de lectura" | El modo **04** borra DTC y datos de diagnóstico; el modo **08** puede activar funciones de control |
| "Todos los vehículos tienen los mismos PIDs genéricos" | Los PIDs están estandarizados, pero cada vehículo implementa un subconjunto (de ahí el descubrimiento con `00/20/40…`) |
| "CAN y línea K cubren el 99 % del parque" | No hay fuente estadística que lo respalde |
| "Todo vehículo posterior a 2008 usa CAN" | Depende del mercado y la normativa. En Latinoamérica hubo línea K después de 2008, como en el Aveo 2014 |
| "UDS da acceso a todos los módulos" | Depende del enrutamiento, la sesión, los servicios disponibles y la autorización del fabricante |
| "Un parámetro propietario es más preciso" | Puede tener más resolución, pero no garantiza un sensor más exacto |
| "El ESP32 soporta CAN directamente" | Integra un controlador TWAI (CAN 2.0), pero necesita un transceptor externo y no admite CAN FD |
| "El ELM327 no sirve para UDS" | Sirve para lecturas `0x22` en CAN. No sirve para flasheo, que de todos modos está fuera del alcance |

El protocolo del Aveo Family 2014 sí está verificado: EOBD sobre ISO 14230-4 (KWP2000), confirmado con un Autel MaxiCheck MX900 ([validacion.md](validacion.md)).

## Hoja de ruta

La secuencia de trabajo, con sus issues, está en [roadmap.md](roadmap.md).
