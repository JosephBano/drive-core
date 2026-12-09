# vehicle-db

Catálogo de parámetros de DriveCore: qué se puede leer de un vehículo, cómo pedirlo y cómo
decodificarlo, descrito con datos versionados en lugar de código (principio 2 de
`docs/vision.md`). En M1.2 la tabla C del firmware se generará a partir de estos archivos.

```
vehicle-db/
├── schema/parameter-v1.schema.json   formato de un catálogo
├── standards/sae-j1979.json          PID legislados (servicio 01)
└── adapters/elm327.json              lecturas del propio adaptador (ATRV)
```

Más adelante, `profiles/<marca>/<modelo>-<año>.json` reunirá lo propio de un modelo (M4.2, #25):
parámetros ampliados (servicios 21/22) y señales difundidas por CAN.

## Consulta y difusión

Son dos tipos de definición distintos y van en listas separadas del mismo archivo:

- **`query`:** parámetros que se **piden** (una solicitud y su respuesta). Fuentes:
  `j1979`, `j1979-2`, `enhanced`, `adapter`. `aldl` está reservada hasta que un vehículo la necesite.
- **`broadcast`:** señales que un módulo **difunde** por CAN, como en un DBC. Se leen
  escuchando en modo *listen-only*, sin transmitir nada. Fuente: `can-broadcast`.

## Campos de una consulta

| Campo | Obligatorio | Descripción |
|---|---|---|
| `id` | sí | ID estable (`^[a-z]+(\.[a-z0-9_]+)+$`). Nunca cambia de significado ni de unidad. Una vez por archivo; entre archivos puede repetirse con la misma unidad (dos modelos con `transmission.temp`), salvo entre `standards/` y `adapters/` |
| `name` | sí | Nombre legible |
| `unit` | `linear`, `ascii_number` | Unidad canónica: rpm, km/h, °C, kPa, V, %, g/s, grados |
| `source` | sí | `j1979`, `j1979-2`, `enhanced`, `adapter` |
| `address` | consultas al vehículo | `functional` (legislado) o la dirección física del módulo en hex. `enhanced` exige dirección física |
| `service` | consultas al vehículo | Servicio en hex. Solo los permitidos para esa fuente en `docs/seguridad.md`; los de DTC (03, 07, 0A, 19) no definen parámetros |
| `pid` / `did` | consultas al vehículo | `pid` (1 byte) para 01, 02 y 21; `did` (2 bytes) para 22. Nunca los dos |
| `command` | `adapter` | Lectura propia del adaptador, sin tráfico en el bus (`ATRV`) |
| `decode` | sí | `linear`, `bitfield` o `ascii_number` |
| `start` | no | Primer byte de datos tras el eco del servicio y el identificador (0 por defecto) |
| `bytes` | `linear`, `bitfield` | Bytes de datos (1 a 4) |
| `signed` | no | Complemento a dos (`linear`) |
| `scale`, `offset` | `linear` | Valor = entero big-endian · `scale` + `offset` |
| `min`, `max` | `linear`, `ascii_number` | Rango físico; debe ser representable con los bytes indicados |
| `fields` | `bitfield` | Campos `{key, name, byte, bit, width}`; `bit` es el menos significativo |
| `examples` | sí | Datos de respuesta y su valor esperado |
| `notes` | no | Aclaraciones |

No hay expresiones arbitrarias: si un parámetro no cabe en `linear` o `bitfield`, se agrega un
tipo de decodificación nuevo, con su prueba.

Una señal de difusión lleva `can_id`, `start_bit`, `length`, `byte_order` (`little_endian` o
`big_endian`, con la numeración de bits de DBC), `signed`, `scale`, `offset`, `min`, `max`,
`cycle_ms` opcional y ejemplos con la trama completa (`frame`).

## Ejemplos obligatorios

Cada definición trae al menos un ejemplo (`data` en hex, sin el eco del servicio ni del
identificador; `response` en texto para el adaptador; `frame` para difusión) con el valor
esperado. El validador los decodifica y los compara. Sirven de documentación y, en M1.2, de
prueba del código generado. Para los PID de J1979 se comprueba además que el decodificador
actual del firmware (`obd_decode`) da lo mismo.

## Servicios permitidos

El validador lee la tabla de servicios de `docs/seguridad.md`: es la única fuente de verdad, sin
listas copiadas. "Permitido" vale para toda consulta; "solo desde perfiles verificados" solo para
`enhanced`, y "J1979-2" solo para `j1979-2`. Si la tabla cambia, cambia lo que se acepta, y un
estado que el validador no entiende es un error. El firmware aplica la misma tabla en tiempo de
ejecución (`obd_policy_authorize`), así que una definición mal hecha no puede convertirse en una
escritura.

## Agregar un parámetro

1. Busca el archivo que corresponde (norma, adaptador o modelo) o crea uno con `format`,
   `version` y `title`.
2. Agrega la definición con al menos un ejemplo tomado de una respuesta real o de la norma.
3. Valida:

   ```sh
   python3 tools/vehicle_db.py check            # todo el catálogo
   make test-contracts                          # también corre en CI
   ```

Nunca incluyas un VIN ni datos de un vehículo concreto que identifiquen a su dueño.
