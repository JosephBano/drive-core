# Alcance y límites de seguridad

DriveCore se conecta a vehículos reales en marcha. Estas reglas son requisitos del firmware, no recomendaciones, y cada una debe tener una prueba automatizada o un paso de validación.

## Conexión física

- **Solo el conector OBD-II de 16 pines** (o el conector de diagnóstico de fábrica en vehículos anteriores a OBD-II). Nunca se empalman buses internos, el arnés de la radio ni el cableado original.
- **Instalación no invasiva:** se conecta y se retira sin herramientas y sin cortar cables.
- La PCB propia (Fase 3) incluye protección contra transitorios automotrices (TVS, ISO 7637-2 como referencia), polaridad inversa, fusible y aislamiento adecuado del transceptor.

## Servicios de diagnóstico permitidos

La capa de transporte **rechaza** cualquier servicio fuera de esta lista antes de enviarlo, sin importar quién lo pida. Así un error en el catálogo o en un perfil no puede convertirse en una escritura.

| Servicio | Nombre | Estado |
| --- | --- | --- |
| `01` | Datos actuales | Permitido |
| `02` | Freeze frame | Permitido |
| `03` | DTC almacenados | Permitido |
| `07` | DTC pendientes | Permitido |
| `09` | Información del vehículo (VIN, CALID) | Permitido |
| `0A` | DTC permanentes | Permitido |
| `21` | KWP2000 ReadDataByLocalIdentifier | Permitido solo desde perfiles verificados (M4) |
| `22` | UDS ReadDataByIdentifier | Permitido solo desde perfiles verificados o J1979-2 (M4) |
| `19` | UDS ReadDTCInformation | Permitido para J1979-2 (M4) |
| `04` | **Borrar DTC y datos de diagnóstico** | **Bloqueado** |
| `08` | **Control de sistemas a bordo** | **Bloqueado** |
| `10` | DiagnosticSessionControl | Bloqueado (las lecturas se hacen en la sesión por defecto) |
| `11` | ECUReset | Bloqueado |
| `14` | ClearDiagnosticInformation (UDS) | Bloqueado |
| `27` | SecurityAccess (seed-key) | Bloqueado |
| `2E` / `3B` | Escritura por identificador | Bloqueado |
| `2F` / `30` | Control de entradas y salidas (actuadores) | Bloqueado |
| `31` | RoutineControl | Bloqueado |
| `34` / `35` / `36` / `37` | Descarga y carga de memoria (flasheo) | Bloqueado |
| `3D` | WriteMemoryByAddress | Bloqueado |

Cualquier servicio que no aparezca está bloqueado por defecto. Para ampliar la lista hace falta un cambio explícito en este documento y en `firmware/components/obd/src/obd_policy.c`.

El catálogo de parámetros también la respeta: `tools/vehicle_db.py` lee esta tabla y rechaza cualquier definición de `vehicle-db/` con un servicio que no esté permitido para su fuente.

La lista se aplica en `obd_policy_authorize()` (`firmware/components/obd/src/obd_policy.c`), que registra cada rechazo. `tests/obd_policy_test.c` lee esta tabla y comprueba los 256 valores posibles, con y sin la bandera `DRIVECORE_OBD_EXTENDED_SERVICES`, que habilita `19`, `21` y `22` con cualquier dato y queda desactivada hasta los perfiles verificados (M4.2). La prueba también fija a mano los servicios bloqueados, así que no basta con editar la tabla para desbloquear uno.

De `22` y `19`, sin la bandera, solo pasan las lecturas legisladas de [J1979-2](j1979-2.md), reconocidas por la solicitud completa (`obd_request_allowed()`): `22` con un único DID `F4xx`, `19 42 33` (DTC de emisiones por máscara) y `19 55 33` (permanentes). Cualquier otro DID o subfunción se rechaza y se registra.

Si en el futuro se ofrece borrar DTC, sería una acción manual desde la app, con confirmación, motor apagado y registro. Se evaluaría como una decisión aparte, nunca como comportamiento automático.

## Comportamiento en el bus

- **Cadencia limitada:** toda solicitud pasa por `obd_limiter` (`firmware/components/obd/src/obd_limiter.c`), que espera al menos 60 ms desde el fin de la respuesta anterior (KWP2000 exige P3min ≥ 55 ms) y admite como máximo 10 solicitudes en cualquier ventana de 1 s. Ambos valores son configurables; el tope por segundo no puede superar 20. `tests/obd_limiter_test.c` recorre telemetría, DTC y VIN con un reloj simulado y comprueba los dos límites. La cadencia actual es de 1 muestra/s con 3 PIDs, más `03`/`07`/`0A` cada minuto y, al conectar, de 1 a 8 solicitudes (`01 00`, `01 20`…) para saber qué PIDs soporta el vehículo; después solo se piden esos. Si `01 00` no obtiene respuesta se prueba además `22 F400` ([J1979-2](j1979-2.md)).
- **Sin martillar al reconectar:** si el adaptador no responde, el enlace cae o el bus contesta `UNABLE TO CONNECT` o `BUS ERROR`, la sesión (`elm327_session.c`) se desconecta y reintenta con espera creciente (1 s, 2 s, 4 s… hasta 60 s) sin tocar el enlace mientras espera. Un `NO DATA` en un PID no cuenta como pérdida de conexión.
- **Nunca un `\r` suelto:** ante una línea vacía el ELM327 repite el último comando, que podría haber enviado otra app (p. ej. `04`) sin pasar por la política. El controlador solo envía comandos que empiezan por un carácter visible y terminan en `\r` (rechaza vacíos, un `\r` suelto o solo espacios); para vaciar la entrada se lee sin transmitir.
- **La captura solo observa:** el modo captura (`elm327_capture`) registra lo que ya se iba a enviar y su respuesta. No agrega solicitudes, no cambia la cadencia y queda por debajo de la política de servicios. Si falla la microSD, se suspende solo la captura.
- **Direccionamiento:** las solicitudes legisladas usan la dirección funcional (`0x7DF` en CAN de 11 bits). Las solicitudes ampliadas usan la dirección física del módulo indicada en el perfil.
- **Escucha pasiva:** cuando se use TWAI, la captura se hace en modo **listen-only**: el ESP32 no transmite ni confirma tramas (ACK) y no puede alterar el bus.
- **Sin inyección:** DriveCore nunca transmite tramas de difusión ni imita a otros módulos.

## Reposo y batería

- Con el motor apagado, DriveCore **deja de consultar** para que los módulos puedan dormirse. Lo decide `power_monitor` (`firmware/components/device/src/power_monitor.c`):

  | Estado | Qué hace | Pasa a |
  | --- | --- | --- |
  | Activo | Muestras OBD a la cadencia normal, `ATRV` en cada muestra | Sospecha, si el OBD calla o responde RPM = 0, **y** el voltaje es < 13,0 V |
  | Sospecha de apagado | Sigue muestreando, sin leer DTC | Activo, si desaparece el indicio; Reposo, si dura 30 s y, cuando el OBD calla, tras 5 solicitudes seguidas sin respuesta |
  | Reposo | Ninguna solicitud OBD; `ATRV` cada 10 s (lo mide el adaptador, sin tráfico en el bus). Si no responde (adaptador ausente), el periodo se duplica hasta 30 s. Si el voltaje vuelve tras un corte del enlace, una sola solicitud de RPM | Activo, si el voltaje llega a 13,2 V, sube ≥ 0,4 V sobre el mínimo de las últimas 3 lecturas (30 s), esa solicitud responde RPM > 0 o el GNSS marca ≥ 10 km/h |

  Con una muestra por segundo, se deja de consultar 30 s después de quitar la llave (prueba en `tests/power_monitor_test.c`). En el Aveo cada intento sin llave tarda ~10 s (búsqueda de protocolo de 7 s hasta `UNABLE TO CONNECT` más la espera de reconexión), así que decide la quinta solicitud. Todos los valores son configurables (`POWER_CONFIG_DEFAULT`).
- El voltaje no basta por sí solo: con el motor en ralentí y cargas como el desempañador o las luces puede bajar de 12 V (ver [vehiculos.md](vehiculos.md)). Por eso hace falta además el indicio OBD, y el voltaje se usa sobre todo para **despertar**. Tampoco basta un umbral absoluto para despertar: con la batería baja, el Aveo en ralentí no pasó de 12,6 V. Lo que delata el arranque es el salto (+0,5 V en 10 s, +1 V en 20 s); la recuperación de la batería tras quitar cargas es mucho más lenta (~0,1 V/min).
- Si el adaptador no informa el voltaje, decide solo el indicio OBD. En reposo se sondea entonces el RPM una vez cada 5 minutos (`obd_probe_ms`; 0 lo desactiva), porque no hay otra forma de saber que el motor arrancó salvo el GNSS.
- Un corte del enlace de más de 30 s (adaptador desconectado, Bluetooth caído) también lleva al reposo, aunque el motor siga en marcha. Si el alternador carga poco (Aveo, 2026-12-09: 12,5 V), al volver el adaptador no hay subida de voltaje que lo delate; por eso se consulta el RPM una vez. Con el adaptador siempre disponible (llave quitada) no hay consultas extra.
- Vehículos con *start-stop*: un semáforo de más de 30 s con el motor detenido puede llevar al reposo; al arrancar, el alternador despierta al dispositivo en menos de 10 s.
- El dispositivo entra en bajo consumo y sigue registrando solo lo que no despierta al vehículo (GNSS opcional).
- El objetivo de consumo en reposo se medirá y documentará en la Fase 3.

## Fuera de alcance permanente

DriveCore **no** implementa ni implementará:

- Reprogramación o flasheo de ECU (UDS `34/36`, J2534 pass-through, remapping o "Stage 1").
- Desbloqueo seed-key, firmas o cualquier forma de `SecurityAccess`.
- Bypass de secure gateways (SGW/SFD), por hardware o por software.
- Clonación de ECU, EEPROM o inmovilizador, ni programación de llaves.
- Activación de actuadores, rutinas o calibraciones.
- Modificación de emisiones o desactivación de sistemas de seguridad.

**Motivos:** riesgo de dejar un módulo inservible o de provocar fallas en marcha, implicaciones legales y de garantía, y el propósito del proyecto (telemetría y diagnóstico confiables). Las contribuciones que agreguen estas capacidades no se aceptarán.

## Portabilidad honesta

En vehículos con gateway, DriveCore documenta qué lee (PIDs legislados y parámetros ampliados verificados) y qué queda fuera a propósito. Ningún vehículo se declara compatible sin un reporte en [vehiculos.md](vehiculos.md).
