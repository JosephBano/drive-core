#!/usr/bin/env python3
"""Validador del catálogo de parámetros (vehicle-db/).

  python3 tools/vehicle_db.py check                 # todo vehicle-db/
  python3 tools/vehicle_db.py check archivo.json    # archivos sueltos

Además del esquema (vehicle-db/schema/parameter-v1.schema.json), comprueba lo que un
esquema JSON no puede expresar: los servicios permitidos según la tabla de
docs/seguridad.md (única fuente de verdad), IDs y solicitudes repetidas, rangos y los
ejemplos de cada definición, que se decodifican y se comparan con el valor esperado.
Requiere el paquete jsonschema.
"""

import copy
import json
import math
import re
import sys
from pathlib import Path

from jsonschema import Draft202012Validator

ROOT = Path(__file__).resolve().parents[1]
CATALOG_DIR = ROOT / "vehicle-db"
SCHEMA_PATH = CATALOG_DIR / "schema" / "parameter-v1.schema.json"
SECURITY_DOC = ROOT / "docs" / "seguridad.md"
QUERY_SOURCES = ("j1979", "j1979-2", "enhanced")
SCHEMA_SERVICE_DEFS = {"j1979": "services_j1979", "j1979-2": "services_j1979_2",
                       "enhanced": "services_enhanced"}


# ---- Política de servicios (docs/seguridad.md) ----

def allowed_services(doc_path=SECURITY_DOC):
    """Servicios permitidos por fuente, leídos de la tabla de servicios.

    "Permitido" vale para toda consulta al vehículo. Los permitidos con condición (M4)
    dicen a quién: "perfiles verificados" → enhanced, "J1979-2" → j1979-2. Un estado que
    empiece por "Permitido" y no se entienda es un error: el documento cambió y este
    validador debe actualizarse con él.
    """
    allowed = {source: set() for source in QUERY_SOURCES}
    rows = 0
    for line in doc_path.read_text(encoding="utf-8").splitlines():
        cells = [cell.strip() for cell in line.strip().strip("|").split("|")]
        if len(cells) != 3:
            continue
        services = re.findall(r"`([0-9A-F]{2})`", cells[0])
        if not services:
            continue
        rows += 1
        state = cells[2].replace("*", "")
        if state == "Permitido":
            targets = QUERY_SOURCES
        elif state.startswith("Permitido"):
            targets = []
            if "perfiles verificados" in state:
                targets.append("enhanced")
            if "J1979-2" in state:
                targets.append("j1979-2")
            if not targets:
                raise ValueError(f"{doc_path}: estado no reconocido: {state!r}")
        elif state.startswith("Bloqueado"):
            targets = []
        else:
            raise ValueError(f"{doc_path}: estado no reconocido: {state!r}")
        for source in targets:
            allowed[source].update(services)
    if rows == 0:
        raise ValueError(f"{doc_path}: no se encontró la tabla de servicios")
    return {source: sorted(services) for source, services in allowed.items()}


def load_schema(policy=None):
    """Esquema con los servicios de docs/seguridad.md como enum por fuente."""
    schema = json.loads(SCHEMA_PATH.read_text(encoding="utf-8"))
    Draft202012Validator.check_schema(schema)
    policy = policy or allowed_services()
    schema = copy.deepcopy(schema)
    for source, name in SCHEMA_SERVICE_DEFS.items():
        schema["$defs"][name]["enum"] = policy[source]
    return schema


# ---- Decodificación (la misma que generará M1.2) ----

def _signed(raw, bits):
    return raw - (1 << bits) if raw & (1 << (bits - 1)) else raw


def decode_linear(definition, data):
    start = definition.get("start", 0)
    size = definition["bytes"]
    if len(data) < start + size:
        raise ValueError(f"faltan bytes: se necesitan {start + size}, hay {len(data)}")
    raw = int.from_bytes(data[start:start + size], "big")
    if definition.get("signed", False):
        raw = _signed(raw, 8 * size)
    return raw * definition["scale"] + definition["offset"]


def decode_bitfield(definition, data):
    if len(data) < definition["bytes"]:
        raise ValueError(f"faltan bytes: se necesitan {definition['bytes']}, hay {len(data)}")
    values = {}
    for field in definition["fields"]:
        width = field.get("width", 1)
        value = (data[field["byte"]] >> field["bit"]) & ((1 << width) - 1)
        values[field["key"]] = bool(value) if width == 1 else value
    return values


ASCII_NUMBER = re.compile(r"^\s*(-?[0-9]+(?:\.[0-9]+)?)\s*[A-Za-z]*\s*>?\s*$")


def decode_ascii_number(response):
    match = ASCII_NUMBER.match(response)
    if not match:
        raise ValueError(f"respuesta sin número: {response!r}")
    return float(match.group(1))


def decode_broadcast(definition, frame):
    length = definition["length"]
    start = definition["start_bit"]
    total = 8 * len(frame)
    if definition["byte_order"] == "little_endian":
        if start + length > total:
            raise ValueError("la señal no cabe en la trama")
        raw = (int.from_bytes(frame, "little") >> start) & ((1 << length) - 1)
    else:
        # DBC (Motorola): start_bit es el bit más significativo, numerado por byte.
        msb = (start // 8) * 8 + (7 - start % 8)
        if msb + length > total:
            raise ValueError("la señal no cabe en la trama")
        raw = (int.from_bytes(frame, "big") >> (total - msb - length)) & ((1 << length) - 1)
    if definition.get("signed", False):
        raw = _signed(raw, length)
    return raw * definition["scale"] + definition["offset"]


def representable_range(scale, offset, bits, signed):
    low, high = (-(1 << (bits - 1)), (1 << (bits - 1)) - 1) if signed else (0, (1 << bits) - 1)
    ends = sorted((low * scale + offset, high * scale + offset))
    return ends[0], ends[1]


def close(a, b):
    return math.isclose(a, b, rel_tol=1e-9, abs_tol=1e-9)


# ---- Comprobaciones ----

def _where(kind, index, definition):
    return f"{kind}[{index}] {definition.get('id', '?')}"


def check_query(definition, where, errors):
    decode = definition["decode"]
    if decode == "linear":
        low, high = representable_range(definition["scale"], definition["offset"],
                                        8 * definition["bytes"], definition.get("signed", False))
        if definition["min"] > definition["max"]:
            errors.append(f"{where}: min mayor que max")
        if definition["min"] < low - 1e-9 or definition["max"] > high + 1e-9:
            errors.append(f"{where}: el rango [{definition['min']}, {definition['max']}] no es "
                          f"representable con estos bytes (va de {low:g} a {high:g})")
    if decode == "bitfield":
        keys = set()
        for field in definition["fields"]:
            if field["byte"] >= definition["bytes"]:
                errors.append(f"{where}: el campo {field['key']} está fuera de los {definition['bytes']} bytes")
            if field["bit"] + field.get("width", 1) > 8:
                errors.append(f"{where}: el campo {field['key']} cruza el límite del byte")
            if field["key"] in keys:
                errors.append(f"{where}: campo repetido {field['key']}")
            keys.add(field["key"])
    if decode == "ascii_number" and definition["min"] > definition["max"]:
        errors.append(f"{where}: min mayor que max")

    for number, example in enumerate(definition["examples"]):
        tag = f"{where}: ejemplo {number}"
        try:
            if decode == "ascii_number":
                if "response" not in example:
                    errors.append(f"{tag}: ascii_number usa 'response', no 'data'")
                    continue
                value = decode_ascii_number(example["response"])
            else:
                if "data" not in example:
                    errors.append(f"{tag}: {decode} usa 'data', no 'response'")
                    continue
                data = bytes.fromhex(example["data"])
                value = (decode_linear if decode == "linear" else decode_bitfield)(definition, data)
        except ValueError as error:
            errors.append(f"{tag}: {error}")
            continue
        expected = example["value"]
        if decode == "bitfield":
            if expected != value:
                errors.append(f"{tag}: se esperaba {expected}, la decodificación da {value}")
        elif not isinstance(expected, (int, float)) or not close(value, expected):
            errors.append(f"{tag}: se esperaba {expected}, la decodificación da {value:g}")
        elif not definition["min"] - 1e-9 <= value <= definition["max"] + 1e-9:
            errors.append(f"{tag}: {value:g} está fuera de [{definition['min']}, {definition['max']}]")


def check_broadcast(definition, where, errors):
    if definition["min"] > definition["max"]:
        errors.append(f"{where}: min mayor que max")
    low, high = representable_range(definition["scale"], definition["offset"], definition["length"],
                                    definition.get("signed", False))
    if definition["min"] < low - 1e-9 or definition["max"] > high + 1e-9:
        errors.append(f"{where}: el rango no es representable con {definition['length']} bits")
    for number, example in enumerate(definition["examples"]):
        tag = f"{where}: ejemplo {number}"
        try:
            value = decode_broadcast(definition, bytes.fromhex(example["frame"]))
        except ValueError as error:
            errors.append(f"{tag}: {error}")
            continue
        if not close(value, example["value"]):
            errors.append(f"{tag}: se esperaba {example['value']}, la decodificación da {value:g}")


def request_key(definition):
    if definition["source"] == "adapter":
        return ("adapter", definition["command"])
    return (definition["source"], definition["address"], definition["service"],
            definition.get("pid") or definition.get("did"), definition.get("start", 0))


def check_document(document, validator, seen_ids=None):
    """Errores de un catálogo ya leído. seen_ids comparte los IDs entre archivos."""
    schema_errors = sorted(validator.iter_errors(document), key=lambda e: list(e.path))
    if schema_errors:
        messages = []
        for error in schema_errors[:5]:
            path = error.json_path
            if error.validator == "enum" and "service" in path:
                messages.append(f"{path}: servicio {error.instance!r} no permitido para esta "
                                "fuente en docs/seguridad.md")
            elif error.validator == "not" and error.validator_value == {}:
                messages.append(f"{path}: la fuente 'aldl' está reservada (aún sin formato)")
            elif error.validator == "not" and set(error.validator_value) == {"required"}:
                fields = ", ".join(error.validator_value["required"])
                messages.append(f"{path}: el campo '{fields}' no corresponde a esta fuente o "
                                "decodificación")
            elif error.validator == "not" and error.validator_value == {"const": "functional"}:
                messages.append(f"{path}: las solicitudes ampliadas van a la dirección física "
                                "del módulo, no a 'functional'")
            elif error.validator == "anyOf" and not error.path:
                messages.append(f"{path}: el catálogo no tiene definiciones ('query' o 'broadcast')")
            else:
                messages.append(f"{path}: {error.message}")
        return messages

    errors = []
    seen_ids = {} if seen_ids is None else seen_ids
    requests = {}
    signals = {}
    for kind in ("query", "broadcast"):
        for index, definition in enumerate(document.get(kind, [])):
            where = _where(kind, index, definition)
            ident = definition["id"]
            if ident in seen_ids:
                errors.append(f"{where}: ID repetido (ya definido en {seen_ids[ident]})")
            else:
                seen_ids[ident] = where
            if kind == "query":
                key = request_key(definition)
                if key in requests:
                    errors.append(f"{where}: misma solicitud y byte de inicio que {requests[key]}")
                requests[key] = where
                check_query(definition, where, errors)
            else:
                key = (definition["can_id"], definition["start_bit"])
                if key in signals:
                    errors.append(f"{where}: misma trama y bit de inicio que {signals[key]}")
                signals[key] = where
                check_broadcast(definition, where, errors)
    return errors


def catalog_files():
    return sorted(p for p in CATALOG_DIR.rglob("*.json") if "schema" not in p.relative_to(CATALOG_DIR).parts)


def check_files(paths, validator=None):
    """Valida los archivos y devuelve {ruta: [errores]} (IDs únicos entre todos)."""
    validator = validator or Draft202012Validator(load_schema())
    seen_ids = {}
    results = {}
    for path in paths:
        try:
            document = json.loads(Path(path).read_text(encoding="utf-8"))
        except ValueError as error:
            results[path] = [f"JSON inválido: {error}"]
            continue
        results[path] = check_document(document, validator, seen_ids)
    return results


def main(argv):
    if len(argv) < 2 or argv[1] != "check":
        print(__doc__.strip(), file=sys.stderr)
        return 2
    paths = [Path(p) for p in argv[2:]] or catalog_files()
    if not paths:
        print("vehicle-db: no hay catálogos", file=sys.stderr)
        return 1
    failed = False
    total = 0
    for path, errors in check_files(paths).items():
        if errors:
            failed = True
            for error in errors:
                print(f"{path}: {error}", file=sys.stderr)
        else:
            document = json.loads(Path(path).read_text(encoding="utf-8"))
            total += len(document.get("query", [])) + len(document.get("broadcast", []))
    if failed:
        return 1
    print(f"vehicle-db: {len(paths)} catálogos, {total} parámetros verificados")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
