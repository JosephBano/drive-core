# Bitácora de pruebas en vehículo

Un archivo por sesión en el vehículo: qué se probó, cómo reaccionó DriveCore (con horas) y
qué se encontró. Sirve para comparar sesiones y para no repetir pruebas.

**Reglas**

- Nunca el VIN ni otros datos personales (decisión 1a): se escribe `<VIN>`.
- Los registros crudos (`build/host/*.log`, `*.jsonl`, `protocols.txt`) quedan solo en el
  equipo de quien hizo la prueba: contienen el VIN y git los ignora.
- Horas locales del registro. Voltajes de `ATRV` (medidos por el adaptador en el pin 16 del
  conector, con ±0,1–0,2 V de diferencia frente a un multímetro en la batería).

## Sesiones

| Fecha | Vehículo | Hardware | Qué se probó |
|---|---|---|---|
| [2026-12-07](2026-12-07-aveo.md) | Aveo 2014 | Laptop + V-LINK | Primera lectura real, VIN, protocolo aprendido, reposo con motor apagado (M0.4–M0.6) |
| [2026-12-09](2026-12-09-aveo-esp8266.md) | Aveo 2014 | ESP8266 (puente) + laptop + V-LINK | Cliente OBD del firmware en un microcontrolador, reposo, cortes del enlace |
| [2026-12-10](2026-12-10-aveo-pids.md) | Aveo 2014 | Laptop + V-LINK; ESP8266 (puente) | PIDs soportados y respuestas con cabeceras (M1.3) |
| [2026-12-10](2026-12-10-aveo-esp32.md) | Aveo 2014 | ESP32 (puente) + laptop + V-LINK | Primera prueba en ESP32, rotación J1979 y despertar en ~6 s tras corte largo (M0.6) |

## Plantilla

```markdown
# AAAA-MM-DD · Vehículo · lo que se probó

**Hardware:** placa, adaptador, versión de firmware o commit.
**Estado del vehículo:** km, batería, recorrido previo, cargas encendidas.

## Pruebas
| Hora | Acción | Reacción de DriveCore | ¿Esperado? |

## Hallazgos
## Cambios que salieron de la sesión
## Pendientes para la próxima
```
