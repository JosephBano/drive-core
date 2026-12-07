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

Cualquier servicio que no aparezca está bloqueado por defecto. Para ampliar la lista hace falta un cambio explícito en este documento y en `firmware/main/obd_policy.c`.

La lista se aplica en `obd_policy_authorize()` (`firmware/main/obd_policy.c`), que registra cada rechazo. `tests/obd_policy_test.c` lee esta tabla y comprueba los 256 valores posibles, con y sin la bandera `DRIVECORE_OBD_EXTENDED_SERVICES`, que habilita `19`, `21` y `22` y queda desactivada hasta M4. La prueba también fija a mano los servicios bloqueados, así que no basta con editar la tabla para desbloquear uno.

Si en el futuro se ofrece borrar DTC, sería una acción manual desde la app, con confirmación, motor apagado y registro. Se evaluaría como una decisión aparte, nunca como comportamiento automático.

## Comportamiento en el bus

- **Cadencia limitada:** se respeta un intervalo mínimo entre solicitudes (para KWP2000, P3min ≥ 55 ms) y un máximo de solicitudes por segundo configurable. La cadencia actual es de 1 muestra/s con 3 PIDs.
- **Direccionamiento:** las solicitudes legisladas usan la dirección funcional (`0x7DF` en CAN de 11 bits). Las solicitudes ampliadas usan la dirección física del módulo indicada en el perfil.
- **Escucha pasiva:** cuando se use TWAI, la captura se hace en modo **listen-only**: el ESP32 no transmite ni confirma tramas (ACK) y no puede alterar el bus.
- **Sin inyección:** DriveCore nunca transmite tramas de difusión ni imita a otros módulos.

## Reposo y batería

- Con el motor apagado (una serie de solicitudes sin respuesta **y** voltaje bajo el umbral configurado, p. ej. < 13,0 V durante N segundos), DriveCore **deja de consultar** para que los módulos puedan dormirse. El voltaje no basta por sí solo: con el motor en ralentí y cargas como el desempañador o las luces puede bajar de 12 V (ver [vehiculos.md](vehiculos.md)).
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
