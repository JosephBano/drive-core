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
# Servicios de DTC: no devuelven parámetros (los DTC van por dtc_monitor).
DTC_SERVICES = {"03", "07", "0A", "19"}
# Archivos compartidos por todos los vehículos: sus IDs no se repiten entre sí.
SHARED_DIRS = ("standards", "adapters")
SERVICES_SECTION = "## Servicios de diagnóstico permitidos"
# Estados de la tabla que permiten un servicio, y para qué fuentes. Cualquier otro texto
# que empiece por "Permitido" es un error: el documento cambió y esto debe actualizarse.
PERMITTED_STATES = {
    "Permitido": QUERY_SOURCES,
    "Permitido solo desde perfiles verificados (M4)": ("enhanced",),
    "Permitido solo desde perfiles verificados o J1979-2 (M4)": ("enhanced", "j1979-2"),
    "Permitido para J1979-2 (M4)": ("j1979-2",),
}
SCHEMA_SERVICE_DEFS = {"j1979": "services_j1979", "j1979-2": "services_j1979_2",
                       "enhanced": "services_enhanced"}


# ---- Política de servicios (docs/seguridad.md) ----

def allowed_services(doc_path=SECURITY_DOC):
    """Servicios permitidos por fuente, leídos de la tabla de servicios.

    Solo se lee la sección de servicios permitidos. Un servicio repetido o un estado que no
    está en PERMITTED_STATES ni empieza por "Bloqueado" es un error, no un permiso.
    """
    allowed = {source: set() for source in QUERY_SOURCES}
    seen = set()
    in_section = False
    for line in doc_path.read_text(encoding="utf-8").splitlines():
        if line.startswith("## "):
            in_section = line.strip() == SERVICES_SECTION
            continue
        if not in_section:
            continue
        cells = [cell.strip() for cell in line.strip().strip("|").split("|")]
        if len(cells) != 3:
            continue
        services = [s.upper() for s in re.findall(r"`([0-9A-Fa-f]{2})`", cells[0])]
        if not services:
            continue
        for service in services:
            if service in seen:
                raise ValueError(f"{doc_path}: el servicio {service} aparece dos veces")
            seen.add(service)
        state = cells[2].replace("*", "").strip()
        if state in PERMITTED_STATES:
            targets = PERMITTED_STATES[state]
        elif state.startswith("Bloqueado"):
            targets = ()
        else:
            raise ValueError(f"{doc_path}: estado no reconocido: {state!r}")
        for source in targets:
            allowed[source].update(services)
    if not seen:
        raise ValueError(f"{doc_path}: no se encontró la tabla de '{SERVICES_SECTION}'")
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
    start = definition.get("start", 0)
    if len(data) < start + definition["bytes"]:
        raise ValueError(f"faltan bytes: se necesitan {start + definition['bytes']}, hay {len(data)}")
    values = {}
    for field in definition["fields"]:
        width = field.get("width", 1)
        value = (data[start + field["byte"]] >> field["bit"]) & ((1 << width) - 1)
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


def same_bitfield(definition, expected, value):
    """Compara un ejemplo de bitfield sin confundir True con 1: un campo de 1 bit es bool,
    uno más ancho es entero."""
    if not isinstance(expected, dict) or set(expected) != set(value):
        return False
    widths = {field["key"]: field.get("width", 1) for field in definition["fields"]}
    for key, wanted in expected.items():
        if widths[key] == 1:
            if not isinstance(wanted, bool) or wanted != value[key]:
                return False
        elif isinstance(wanted, bool) or not isinstance(wanted, int) or wanted != value[key]:
            return False
    return True


# ---- Comprobaciones ----

def _where(kind, index, definition):
    return f"{kind}[{index}] {definition.get('id', '?')}"


def check_query(definition, where, errors):
    decode = definition["decode"]
    if definition.get("service") in DTC_SERVICES:
        errors.append(f"{where}: el servicio {definition['service']} es de DTC y no define "
                      "parámetros (los DTC se leen con dtc_monitor)")
    did = definition.get("did_j1979_2")
    if did is not None and (definition["service"] != "01" or did != "F4" + definition["pid"]):
        errors.append(f"{where}: did_j1979_2 debe ser F4 y el PID, y solo para el servicio 01")
    if decode == "linear":
        low, high = representable_range(definition["scale"], definition["offset"],
                                        8 * definition["bytes"], definition.get("signed", False))
        if definition["min"] > definition["max"]:
            errors.append(f"{where}: min mayor que max")
        if definition["min"] < low - 1e-9 or definition["max"] > high + 1e-9:
            errors.append(f"{where}: el rango [{definition['min']}, {definition['max']}] no es "
                          f"representable con estos bytes (va de {low:g} a {high:g})")
    if decode == "bitfield":
        before = len(errors)
        keys = set()
        for field in definition["fields"]:
            if field["byte"] >= definition["bytes"]:
                errors.append(f"{where}: el campo {field['key']} está fuera de los {definition['bytes']} bytes")
            if field["bit"] + field.get("width", 1) > 8:
                errors.append(f"{where}: el campo {field['key']} cruza el límite del byte")
            if field["key"] in keys:
                errors.append(f"{where}: campo repetido {field['key']}")
            keys.add(field["key"])
        if len(errors) > before:
            return  # con campos mal ubicados los ejemplos no se pueden decodificar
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
            if not same_bitfield(definition, expected, value):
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
        elif not definition["min"] - 1e-9 <= value <= definition["max"] + 1e-9:
            errors.append(f"{tag}: {value:g} está fuera de [{definition['min']}, {definition['max']}]")


def request_key(definition):
    if definition["source"] == "adapter":
        return ("adapter", definition["command"])
    return (definition["source"], definition["address"], definition["service"],
            definition.get("pid") or definition.get("did"), definition.get("start", 0))


def check_document(document, validator, seen_ids=None, origin="", shared=False):
    """Errores de un catálogo ya leído.

    seen_ids comparte los IDs entre archivos: un ID se define una vez por archivo. Entre
    archivos puede repetirse (dos vehículos con transmission.temp, o un perfil que lee
    engine.coolant_temp por otra fuente) siempre con la misma unidad (docs/contrato-v3.md),
    salvo entre archivos compartidos (standards/, adapters/), donde sería ambiguo.
    """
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
            unit = definition.get("unit")
            previous = seen_ids.get(ident, [])
            for other_origin, other_where, other_unit, other_shared in previous:
                if other_origin == origin:
                    errors.append(f"{where}: ID repetido en el archivo (ya definido en {other_where})")
                elif shared and other_shared:
                    errors.append(f"{where}: ID repetido entre catálogos compartidos ({other_origin})")
                elif unit != other_unit:
                    errors.append(f"{where}: {ident} usa '{unit}' y en {other_origin} '{other_unit}'; "
                                  "un ID nunca cambia de unidad")
            seen_ids.setdefault(ident, []).append((origin, where, unit, shared))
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


def is_shared(path):
    try:
        parts = Path(path).resolve().relative_to(CATALOG_DIR).parts
    except ValueError:
        return False
    return bool(parts) and parts[0] in SHARED_DIRS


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
        results[path] = check_document(document, validator, seen_ids, str(path), is_shared(path))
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
