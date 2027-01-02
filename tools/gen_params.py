#!/usr/bin/env python3
"""Genera la tabla C de parámetros (obd_params.h y obd_params.c) desde vehicle-db/.

  python3 tools/gen_params.py SALIDA                  # vehicle-db/standards/*.json
  python3 tools/gen_params.py SALIDA catalogo.json... # catálogos sueltos (pruebas)

Lo ejecutan la compilación del firmware, las pruebas y los sketches: solo usa la biblioteca
estándar. No sustituye a tools/vehicle_db.py, que valida el catálogo; aquí, todo lo que no
se sepa convertir a C es un error, para que ningún parámetro falte sin aviso.
"""

import json
import math
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
COMMON_KEYS = {"id", "name", "source", "address", "service", "pid", "did_j1979_2", "decode", "start", "bytes", "examples", "notes"}
DECODE_KEYS = {"linear": COMMON_KEYS | {"unit", "signed", "scale", "offset", "min", "max"},
               "bitfield": COMMON_KEYS | {"fields"}}
FIELD_KEYS = {"key", "name", "byte", "bit", "width"}
# Los que responden con el eco del servicio y del PID, como espera obd_decode_param(). Qué se
# puede enviar al vehículo lo decide docs/seguridad.md, no esta lista.
SERVICES = ("01", "02")

HEADER = """\
// Generado por tools/gen_params.py desde vehicle-db/. No editar.
#ifndef DRIVECORE_OBD_PARAMS_H
#define DRIVECORE_OBD_PARAMS_H

#include <stdbool.h>
#include <stdint.h>

#define OBD_CATALOG_VERSION UINT32_C(@CATALOG_VERSION@)

// Un valor por parámetro; en los de bits, uno por campo (parámetro_campo).
typedef enum {
@ENUM@
    OBD_PARAM_COUNT
} obd_param_t;

// Valor = (bits [shift, shift + width) del entero big-endian de los bytes
// [start, start + bytes)) * scale + offset.
typedef struct {
    uint8_t service;
    uint8_t pid;
    uint8_t start; // tras el eco del servicio y el PID
    uint8_t bytes; // 1 a 4
    uint8_t shift;
    uint8_t width;
    bool is_signed;
    double scale;
    double offset;
    const char *id; // el de vehicle-db/
} obd_param_def_t;

extern const obd_param_def_t OBD_PARAMS[OBD_PARAM_COUNT];

#endif
"""

SOURCE = """\
// Generado por tools/gen_params.py desde vehicle-db/. No editar.
#include "obd_params.h"

const obd_param_def_t OBD_PARAMS[OBD_PARAM_COUNT] = {
@ROWS@
};
"""


def integer(value, low, high, what):
    if not isinstance(value, int) or isinstance(value, bool) or not low <= value <= high:
        raise ValueError(f"{what} debe ser un entero de {low} a {high}, es {value!r}")
    return value


def number(value, what):
    if not isinstance(value, (int, float)) or isinstance(value, bool) or not math.isfinite(value):
        raise ValueError(f"{what} debe ser un número finito, es {value!r}")
    return float(value)


def check_keys(item, known):
    unknown = item.keys() - known
    if unknown:
        raise ValueError(f"campos que no se saben generar: {', '.join(sorted(unknown))}")


def rows(definition):
    """Filas (nombre, valores) de la tabla para una definición de consulta."""
    if definition["source"] != "j1979":
        raise ValueError(f"source '{definition['source']}' todavía no se genera")
    decode = definition["decode"]
    if decode not in DECODE_KEYS:
        raise ValueError(f"decode '{decode}' todavía no se genera")
    check_keys(definition, DECODE_KEYS[decode])
    if definition["address"] != "functional":
        raise ValueError(f"address '{definition['address']}' todavía no se genera")
    if definition["service"] not in SERVICES:
        raise ValueError(f"service '{definition['service']}' no se genera")
    if not re.fullmatch(r"[0-9A-F]{2}", definition["pid"]):
        raise ValueError(f"pid '{definition['pid']}' debe tener dos dígitos hexadecimales")

    # El firmware lo deduce del PID (obd_j1979_2.c): el catálogo no puede decir otra cosa.
    did = definition.get("did_j1979_2")
    if did is not None and (definition["service"] != "01" or did != "F4" + definition["pid"]):
        raise ValueError(f"did_j1979_2 '{did}' no corresponde al PID")

    size = integer(definition["bytes"], 1, 4, "bytes")
    start = integer(definition.get("start", 0), 0, 0xFF, "start")
    request = f"0x{definition['service']}, 0x{definition['pid']}, {start}, {size}"

    if decode == "linear":
        signed = definition.get("signed", False)
        if not isinstance(signed, bool):
            raise ValueError(f"signed debe ser true o false, es {signed!r}")
        scale, offset = (number(definition[key], key) for key in ("scale", "offset"))
        yield definition["id"], f"{request}, 0, {8 * size}, {str(signed).lower()}, {scale!r}, {offset!r}"
        return
    if not definition["fields"]:
        raise ValueError("fields está vacío")
    for field in definition["fields"]:
        check_keys(field, FIELD_KEYS)
        width = field.get("width", 1)
        byte = integer(field["byte"], 0, size - 1, f"byte de {field['key']}")
        bit = integer(field["bit"], 0, 8 - integer(width, 1, 8, "width"), f"bit de {field['key']}")
        shift = 8 * (size - 1 - byte) + bit
        yield f"{definition['id']}.{field['key']}", f"{request}, {shift}, {width}, false, 1.0, 0.0"


def generate(paths):
    table = {}
    for path in paths:
        try:
            document = json.loads(path.read_text(encoding="utf-8"))
            if not isinstance(document, dict) or document.get("format") != "drivecore-parameters":
                raise ValueError("no es un catálogo de parámetros")
            if document.get("version") != 1:
                raise ValueError(f"versión {document.get('version')!r} desconocida")
            if "broadcast" in document:
                raise ValueError("'broadcast' todavía no se genera")
            for definition in document["query"]:
                try:
                    for ident, values in rows(definition):
                        if not re.fullmatch(r"[a-z]+(\.[a-z0-9_]+)+", ident):
                            raise ValueError(f"'{ident}' no es un ID válido")
                        name = "OBD_PARAM_" + ident.upper().replace(".", "_")
                        if name in table:
                            raise ValueError(f"{name} repetido")
                        table[name] = f'    [{name}] = {{{values}, "{ident}"}},'
                except KeyError as error:
                    raise ValueError(f"{definition.get('id', '?')}: falta {error}") from None
                except ValueError as error:
                    raise ValueError(f"{definition.get('id', '?')}: {error}") from None
        except KeyError as error:
            raise ValueError(f"{path}: falta {error}") from None
        except ValueError as error:
            raise ValueError(f"{path}: {error}") from None
    if not table:
        raise ValueError("sin parámetros que generar")
    revision = (ROOT / "vehicle-db" / "CATALOG_VERSION").read_text(encoding="utf-8").strip()
    if not re.fullmatch(r"[1-9][0-9]{0,9}", revision) or int(revision) > 0xFFFFFFFF:
        raise ValueError("CATALOG_VERSION debe ser un entero positivo de 32 bits")
    header = HEADER.replace("@CATALOG_VERSION@", revision)
    header = header.replace("@ENUM@", "\n".join(f"    {name}," for name in table))
    return header, SOURCE.replace("@ROWS@", "\n".join(table.values()))


def main(argv):
    if len(argv) < 2:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    paths = [Path(p) for p in argv[2:]] or sorted((ROOT / "vehicle-db" / "standards").glob("*.json"))
    try:
        header, source = generate(paths)
        out = Path(argv[1])
        out.mkdir(parents=True, exist_ok=True)
        for name, text in (("obd_params.h", header), ("obd_params.c", source)):
            # Sin cambios no se toca: cp y arduino-cli recompilan según la fecha.
            file = out / name
            if not file.exists() or file.read_text(encoding="utf-8") != text:
                file.write_text(text, encoding="utf-8")
    except (OSError, ValueError) as error:
        print(f"gen_params: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
