"""Pruebas del catálogo de parámetros (M1.1, issue #11).

- Los catálogos de vehicle-db/ son válidos.
- Los ejemplos válidos (tests/fixtures/vehicle-db/valid) pasan, y cada caso inválido
  (mutaciones de esos ejemplos, en invalid_cases) falla por el motivo esperado: incompletas,
  servicios fuera de docs/seguridad.md, rangos, ejemplos, mezclas consulta/difusión.
- Los servicios se leen de docs/seguridad.md: si la tabla cambia, cambia lo que se acepta.
- Los PID de J1979 decodifican igual en el catálogo que en obd_decode() del firmware.
"""

import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

from jsonschema import Draft202012Validator

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import vehicle_db  # noqa: E402

FIXTURES = ROOT / "tests" / "fixtures" / "vehicle-db"
BLOCKED = {"04", "08", "10", "11", "14", "27", "2E", "3B", "2F", "30", "31",
           "34", "35", "36", "37", "3D"}


def fail(message):
    raise SystemExit(f"check_vehicle_db: {message}")


def check_catalog():
    results = vehicle_db.check_files(vehicle_db.catalog_files())
    for path, errors in results.items():
        if errors:
            fail(f"{path}: {errors}")
    ids = {d["id"] for p in results for d in json.loads(Path(p).read_text())["query"]}
    # Lo que emite hoy telemetry-v2 (rpm, speed_kmh, coolant_c, battery_v).
    expected = {"engine.rpm", "vehicle.speed", "engine.coolant_temp", "vehicle.battery_voltage"}
    if ids != expected:
        fail(f"el catálogo debe cubrir {sorted(expected)}, tiene {sorted(ids)}")


def load_valid(name):
    return json.loads((FIXTURES / "valid" / f"{name}.json").read_text(encoding="utf-8"))


RPM = {"id": "engine.rpm", "name": "Régimen del motor", "unit": "rpm", "source": "j1979",
       "address": "functional", "service": "01", "pid": "0C", "decode": "linear", "bytes": 2,
       "signed": False, "scale": 0.25, "offset": 0, "min": 0, "max": 16383.75,
       "examples": [{"data": "1AF8", "value": 1726}]}
ATRV = {"id": "vehicle.battery_voltage", "name": "Voltaje", "unit": "V", "source": "adapter",
        "command": "ATRV", "decode": "ascii_number", "min": 0, "max": 40,
        "examples": [{"response": "12.4V", "value": 12.4}]}


def catalog(query=None, broadcast=None):
    document = {"format": "drivecore-parameters", "version": 1, "title": "Prueba"}
    if query is not None:
        document["query"] = query
    if broadcast is not None:
        document["broadcast"] = broadcast
    return document


def edit(base, **changes):
    """Copia de base con cambios; un valor None borra el campo."""
    definition = json.loads(json.dumps(base))
    for key, value in changes.items():
        if value is None:
            definition.pop(key, None)
        else:
            definition[key] = value
    return definition


def invalid_cases():
    """(nombre, catálogo, texto que debe aparecer en algún error)."""
    monitor = load_valid("bitfield")["query"][0]
    enhanced = load_valid("enhanced")["query"][0]
    little, big = load_valid("broadcast")["broadcast"]
    fields = json.loads(json.dumps(monitor["fields"]))
    return [
        # Incompletas
        ("sin escala", catalog([edit(RPM, scale=None)]), "'scale' is a required property"),
        ("sin ejemplos", catalog([edit(RPM, examples=None)]), "'examples' is a required property"),
        ("sin definiciones", catalog(), "no tiene definiciones"),
        # Servicios fuera de docs/seguridad.md
        ("04 borrar DTC", catalog([edit(RPM, service="04")]), "servicio '04' no permitido"),
        ("2E escritura", catalog([edit(enhanced, service="2E")]), "servicio '2E' no permitido"),
        ("27 acceso de seguridad", catalog([edit(enhanced, service="27", pid="01", did=None)]),
         "servicio '27' no permitido"),
        ("22 desde j1979", catalog([edit(RPM, service="22", did="F40C", pid=None)]),
         "servicio '22' no permitido"),
        ("servicio de DTC", catalog([edit(RPM, service="03")]), "es de DTC y no define parámetros"),
        # Direcciones, identificadores y unidades
        ("ampliado funcional", catalog([edit(enhanced, address="functional")]), "dirección física del módulo"),
        ("pid y did", catalog([edit(RPM, did="000C")]), "el campo 'did' no corresponde"),
        ("unidad no canónica", catalog([edit(RPM, unit="mph")]), "'mph' is not one of"),
        ("id inválido", catalog([edit(RPM, id="Engine.RPM")]), "does not match"),
        ("hex demasiado largo", catalog([edit(RPM, examples=[{"data": "00" * 65, "value": 0}])]),
         "is too long"),
        # Rangos y ejemplos
        ("ejemplo incorrecto", catalog([edit(RPM, examples=[{"data": "1AF8", "value": 1700}])]), "se esperaba 1700"),
        ("ejemplo corto", catalog([edit(RPM, examples=[{"data": "1A", "value": 0}])]), "faltan bytes"),
        ("rango no representable", catalog([edit(RPM, max=20000)]), "no es representable"),
        ("min mayor que max", catalog([edit(RPM, min=100, max=50)]), "min mayor que max"),
        ("ejemplo fuera de rango", catalog([edit(RPM, max=1000)]), "está fuera de [0, 1000]"),
        # Bitfield
        ("bitfield con unidad", catalog([edit(monitor, unit="%")]), "el campo 'unit' no corresponde"),
        ("bitfield byte fuera del esquema", catalog([edit(monitor, fields=[dict(fields[0], byte=5)])]),
         "is greater than the maximum"),
        ("bitfield byte fuera de bytes", catalog([edit(monitor, bytes=2, fields=[dict(fields[0], byte=2)],
                                                       examples=[{"data": "0000", "value": {"mil": False}}])]),
         "fuera de los 2 bytes"),
        ("bitfield cruza byte", catalog([edit(monitor, fields=[fields[0], dict(fields[1], bit=3)])]),
         "cruza el límite del byte"),
        ("bitfield 1 en vez de true", catalog([edit(monitor, examples=[{"data": "83076500",
                                                                        "value": {"mil": 1, "dtc_count": 3}}])]),
         "se esperaba"),
        ("bitfield true en vez de entero", catalog([edit(monitor, examples=[{"data": "81076500",
                                                                             "value": {"mil": True, "dtc_count": True}}])]),
         "se esperaba"),
        ("bitfield ignora start", catalog([edit(monitor, start=1, examples=[{"data": "0083076500",
                                                                             "value": {"mil": False, "dtc_count": 0}}])]),
         "se esperaba"),
        # Adaptador
        ("adaptador comando", catalog([edit(ATRV, command="ATMA")]), "'ATMA' is not one of"),
        ("adaptador con servicio", catalog([edit(ATRV, service="01")]), "el campo 'service' no corresponde"),
        ("ascii_number con offset", catalog([edit(ATRV, offset=1)]), "el campo 'offset' no corresponde"),
        ("ascii_number fuera del adaptador", catalog([edit(RPM, decode="ascii_number", bytes=None, scale=None,
                                                           offset=None, signed=None,
                                                           examples=[{"response": "800", "value": 800}])]),
         "'adapter' was expected"),
        ("aldl reservado", catalog([edit(RPM, source="aldl")]), "'aldl' está reservada"),
        # Repeticiones
        ("id repetido", catalog([RPM, edit(RPM, pid="0D")]), "ID repetido en el archivo"),
        ("solicitud repetida", catalog([RPM, edit(RPM, id="engine.speed_rpm")]), "misma solicitud"),
        # Consulta y difusión no se mezclan
        ("difusión con servicio", catalog(broadcast=[edit(little, service="01")]), "Additional properties are not allowed"),
        ("consulta en difusión", catalog(broadcast=[RPM]), "were unexpected"),
        ("difusión en consulta", catalog([little]), "Additional properties are not allowed"),
        ("difusión ejemplo incorrecto", catalog(broadcast=[edit(big, examples=[{"frame": "FF9C000000000000", "value": 10}])]),
         "se esperaba 10"),
        ("difusión fuera de rango", catalog(broadcast=[edit(little, max=50)]), "está fuera de [0, 50]"),
    ]


def check_fixtures():
    for path in sorted((FIXTURES / "valid").glob("*.json")):
        errors = vehicle_db.check_files([path])[path]
        if errors:
            fail(f"{path.name} debería ser válido: {errors}")

    validator = Draft202012Validator(vehicle_db.load_schema())
    cases = invalid_cases()
    for name, document, needle in cases:
        errors = vehicle_db.check_document(document, validator)
        if not errors:
            fail(f"caso '{name}' debería ser inválido")
        if not any(needle in error for error in errors):
            fail(f"caso '{name}': se esperaba un error con {needle!r}, hubo {errors}")

    # Entre archivos: el mismo ID con la misma unidad vale (dos modelos); otra unidad no, y
    # dos catálogos compartidos no pueden definir el mismo ID.
    seen = {}
    trans = edit(enhanced_definition(), id="transmission.temp")
    if vehicle_db.check_document(catalog([trans]), validator, seen, "profiles/a.json"):
        fail("primer perfil debería ser válido")
    if vehicle_db.check_document(catalog([edit(trans, address="18DA18F1")]), validator, seen, "profiles/b.json"):
        fail("el mismo ID con la misma unidad en otro perfil debería ser válido")
    errors = vehicle_db.check_document(catalog([edit(trans, unit="kPa", min=-40, max=200)]), validator, seen,
                                       "profiles/c.json")
    if not any("nunca cambia de unidad" in error for error in errors):
        fail(f"otra unidad para el mismo ID debía fallar: {errors}")
    seen = {}
    vehicle_db.check_document(catalog([RPM]), validator, seen, "standards/a.json", shared=True)
    errors = vehicle_db.check_document(catalog([edit(RPM, pid="0D")]), validator, seen, "standards/b.json", shared=True)
    if not any("catálogos compartidos" in error for error in errors):
        fail(f"dos catálogos compartidos con el mismo ID debían fallar: {errors}")
    return len(cases)


def enhanced_definition():
    return load_valid("enhanced")["query"][0]


def check_policy():
    policy = vehicle_db.allowed_services()
    if policy["j1979"] != ["01", "02", "03", "07", "09", "0A"]:
        fail(f"servicios j1979 inesperados: {policy['j1979']}")
    if not {"21", "22"} <= set(policy["enhanced"]) or "19" in policy["enhanced"]:
        fail(f"servicios enhanced inesperados: {policy['enhanced']}")
    if not {"19", "22"} <= set(policy["j1979-2"]) or "21" in policy["j1979-2"]:
        fail(f"servicios j1979-2 inesperados: {policy['j1979-2']}")
    for source, services in policy.items():
        if BLOCKED & set(services):
            fail(f"{source} admite servicios bloqueados: {sorted(BLOCKED & set(services))}")

    table = vehicle_db.SECURITY_DOC.read_text(encoding="utf-8")
    with tempfile.TemporaryDirectory() as tmp:
        # Si la tabla bloquea el 22, una definición ampliada con 22 deja de ser válida.
        doc = Path(tmp) / "seguridad.md"
        doc.write_text(table.replace("| UDS ReadDataByIdentifier | Permitido solo desde perfiles verificados o J1979-2 (M4) |",
                                     "| UDS ReadDataByIdentifier | Bloqueado |"), encoding="utf-8")
        stricter = vehicle_db.allowed_services(doc)
        if "22" in stricter["enhanced"] or "22" in stricter["j1979-2"]:
            fail("la tabla modificada no se aplicó")
        validator = Draft202012Validator(vehicle_db.load_schema(stricter))
        enhanced = json.loads((FIXTURES / "valid" / "enhanced.json").read_text(encoding="utf-8"))
        errors = vehicle_db.check_document(enhanced, validator)
        if not any("servicio '22' no permitido" in error for error in errors):
            fail(f"con el 22 bloqueado en la tabla, la definición debía fallar: {errors}")

        # Un estado que no se entiende es un error, no un permiso por omisión.
        doc.write_text(table.replace("| Datos actuales | Permitido |", "| Datos actuales | Permitido a veces |"),
                       encoding="utf-8")
        try:
            vehicle_db.allowed_services(doc)
        except ValueError:
            pass
        else:
            fail("un estado desconocido en la tabla debía rechazarse")
        # Solo cuenta la sección de servicios: una tabla parecida en otra sección no permite nada.
        doc.write_text(table + "\n## Otra sección\n\n| `27` | SecurityAccess | Permitido |\n", encoding="utf-8")
        if "27" in vehicle_db.allowed_services(doc)["enhanced"]:
            fail("una fila fuera de la sección de servicios no debe contar")
        # Un servicio repetido en la tabla es un error.
        doc.write_text(table.replace("| `02` | Freeze frame | Permitido |",
                                     "| `02` | Freeze frame | Permitido |\n| `02` | Otra vez | Bloqueado |"),
                       encoding="utf-8")
        try:
            vehicle_db.allowed_services(doc)
        except ValueError:
            pass
        else:
            fail("un servicio repetido en la tabla debía rechazarse")
        # Un permiso condicionado con texto añadido no se interpreta a medias.
        doc.write_text(table.replace("Permitido solo desde perfiles verificados (M4)",
                                     "Permitido solo desde perfiles verificados y con algo nuevo (M4)"),
                       encoding="utf-8")
        try:
            vehicle_db.allowed_services(doc)
        except ValueError:
            pass
        else:
            fail("un estado condicionado desconocido debía rechazarse")
        # Hex en minúsculas en la tabla se reconoce (no se omite en silencio).
        doc.write_text(table.replace("| `0A` | DTC permanentes |", "| `0a` | DTC permanentes |"), encoding="utf-8")
        if "0A" not in vehicle_db.allowed_services(doc)["j1979"]:
            fail("`0a` en minúsculas debía reconocerse")
        doc.write_text("# Sin tabla\n", encoding="utf-8")
        try:
            vehicle_db.allowed_services(doc)
        except ValueError:
            pass
        else:
            fail("un documento sin tabla debía rechazarse")


HARNESS = r"""
#include "obd.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    // argv: pid datos-hex ... (en pares)
    for (int i = 1; i + 1 < argc; i += 2) {
        uint8_t response[16] = {0x41, (uint8_t)strtoul(argv[i], NULL, 16)};
        size_t length = 2;
        for (const char *p = argv[i + 1]; p[0] && p[1] && length < sizeof response; p += 2) {
            char byte[3] = {p[0], p[1], 0};
            response[length++] = (uint8_t)strtoul(byte, NULL, 16);
        }
        double value;
        if (!obd_decode(response[1], response, length, &value)) {
            printf("x\n");
        } else {
            printf("%.6f\n", value);
        }
    }
    return 0;
}
"""


def check_firmware_decoder():
    catalog = json.loads((ROOT / "vehicle-db" / "standards" / "sae-j1979.json").read_text(encoding="utf-8"))
    cases = []
    for definition in catalog["query"]:
        if definition["service"] == "01" and definition["decode"] == "linear":
            for example in definition["examples"]:
                cases.append((definition["id"], definition["pid"], example["data"], example["value"]))
    core = ROOT / "firmware" / "components" / "obd"
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / "harness.c"
        binary = Path(tmp) / "harness"
        source.write_text(HARNESS, encoding="utf-8")
        compiler = os.environ.get("CC", "cc")
        subprocess.run([compiler, "-std=c11", "-DDRIVECORE_OBD_POLICY_SILENT", f"-I{core / 'include'}", str(source),
                        str(core / "src" / "obd.c"), str(core / "src" / "obd_policy.c"), "-lm", "-o", str(binary)],
                       check=True)
        args = [str(binary)]
        for _, pid, data, _ in cases:
            args += [pid, data]
        output = subprocess.run(args, check=True, capture_output=True, text=True).stdout.split()
    for (ident, pid, data, value), line in zip(cases, output, strict=True):
        if line == "x" or not vehicle_db.close(float(line), value):
            fail(f"{ident} (PID {pid}, {data}): catálogo {value}, firmware {line}")
    return len(cases)


def main():
    check_catalog()
    invalid = check_fixtures()
    check_policy()
    cases = check_firmware_decoder()
    print(f"vehicle-db: catálogo válido, {invalid} definiciones inválidas rechazadas, "
          f"{cases} ejemplos iguales al decodificador del firmware")


if __name__ == "__main__":
    main()
