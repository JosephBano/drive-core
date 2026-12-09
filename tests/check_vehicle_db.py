"""Pruebas del catálogo de parámetros (M1.1, issue #11).

- Los catálogos de vehicle-db/ son válidos.
- Los ejemplos válidos pasan y cada inválido falla por el motivo esperado (incompletas,
  servicios fuera de docs/seguridad.md, rangos, ejemplos, mezclas consulta/difusión).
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


def check_fixtures():
    for path in sorted((FIXTURES / "valid").glob("*.json")):
        errors = vehicle_db.check_files([path])[path]
        if errors:
            fail(f"{path.name} debería ser válido: {errors}")

    expected = json.loads((FIXTURES / "invalid" / "expected.json").read_text(encoding="utf-8"))
    files = {p.name for p in (FIXTURES / "invalid").glob("*.json")} - {"expected.json"}
    if files != set(expected):
        fail(f"invalid/expected.json no coincide con los archivos: {sorted(files ^ set(expected))}")
    for name, needle in sorted(expected.items()):
        path = FIXTURES / "invalid" / name
        errors = vehicle_db.check_files([path])[path]
        if not errors:
            fail(f"{name} debería ser inválido")
        if not any(needle in error for error in errors):
            fail(f"{name}: se esperaba un error con {needle!r}, hubo {errors}")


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
    core = ROOT / "firmware" / "main"
    with tempfile.TemporaryDirectory() as tmp:
        source = Path(tmp) / "harness.c"
        binary = Path(tmp) / "harness"
        source.write_text(HARNESS, encoding="utf-8")
        compiler = os.environ.get("CC", "cc")
        subprocess.run([compiler, "-std=c11", "-DDRIVECORE_OBD_POLICY_SILENT", f"-I{core}", str(source),
                        str(core / "obd.c"), str(core / "obd_policy.c"), "-lm", "-o", str(binary)],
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
    check_fixtures()
    check_policy()
    cases = check_firmware_decoder()
    invalid = len(json.loads((FIXTURES / "invalid" / "expected.json").read_text(encoding="utf-8")))
    print(f"vehicle-db: catálogo válido, {invalid} definiciones inválidas rechazadas, "
          f"{cases} ejemplos iguales al decodificador del firmware")


if __name__ == "__main__":
    main()
