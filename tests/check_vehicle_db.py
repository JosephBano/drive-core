"""Pruebas del catálogo de parámetros (M1.1 y M1.2, issues #11 y #12).

- Los catálogos de vehicle-db/ son válidos.
- Los ejemplos válidos (tests/fixtures/vehicle-db/valid) pasan, y cada caso inválido
  (mutaciones de esos ejemplos, en invalid_cases) falla por el motivo esperado: incompletas,
  servicios fuera de docs/seguridad.md, rangos, ejemplos, mezclas consulta/difusión.
- Los servicios se leen de docs/seguridad.md: si la tabla cambia, cambia lo que se acepta.
- Todos los ejemplos de standards/ decodifican igual en el firmware, con la tabla C que
  genera tools/gen_params.py. Un parámetro nuevo llega al firmware solo con editar el JSON.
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
    # M1.4 (#14): PID de motor y entorno de SAE J1979.
    expected |= {"engine.load", "engine.intake_pressure", "engine.timing_advance", "engine.intake_temp",
                 "engine.maf", "engine.throttle", "engine.run_time", "fuel.trim_short_bank1",
                 "fuel.trim_long_bank1", "fuel.level", "ambient.pressure", "ambient.temp",
                 "module.voltage", "obd.monitor_status"}
    if not expected <= ids:
        fail(f"al catálogo le falta {sorted(expected - ids)}")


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
        # Equivalencia J1979-2
        ("DID de otro PID", catalog([edit(RPM, did_j1979_2="F40D")]), "did_j1979_2 debe ser F4 y el PID"),
        ("DID fuera de F4xx", catalog([edit(RPM, did_j1979_2="F10C")]), "does not match"),
        ("DID equivalente en ampliado", catalog([edit(enhanced, did_j1979_2="F40C")]),
         "el campo 'did_j1979_2' no corresponde"),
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
#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static void check(obd_param_t param, const char *hex, double expected, bool only_one)
{
    // Búfer del tamaño exacto: AddressSanitizer detecta cualquier lectura de más.
    size_t length = strlen(hex) / 2;
    uint8_t *response = malloc(length);
    assert(response);
    for (size_t i = 0; i < length; ++i) {
        const char byte[] = {hex[2 * i], hex[2 * i + 1], 0};
        response[i] = (uint8_t)strtoul(byte, NULL, 16);
    }
    double value;
    assert(obd_decode_param(param, response, length, &value));
    assert(fabs(value - expected) <= 1e-9 * fmax(1.0, fabs(expected)));
    assert(!obd_decode_param(param, response, length, NULL));
    assert(!obd_decode_param(param, NULL, length, &value));
    assert(!obd_decode_param(OBD_PARAM_COUNT, response, length, &value));
    assert(!obd_decode_param((obd_param_t)-1, response, length, &value));

    // Por PID, solo si ese PID lleva un único parámetro.
    double by_pid = 12345.0;
    if (response[0] == 0x41) {
        assert(obd_decode(response[1], response, length, &by_pid) == only_one);
        assert(by_pid == (only_one ? value : 12345.0));
    }

    for (size_t byte = 0; byte < 2; ++byte) { // eco de otro servicio u otro PID
        response[byte] ^= 1;
        assert(!obd_decode_param(param, response, length, &value));
        response[byte] ^= 1;
    }
    free(response);
}

// La respuesta más larga que todavía no alcanza para el parámetro.
static void check_short(obd_param_t param, uint8_t service, uint8_t pid, size_t length)
{
    for (size_t n = 0; n <= length; ++n) {
        uint8_t *response = calloc(n ? n : 1, 1);
        assert(response);
        if (n > 0) response[0] = (uint8_t)(service + 0x40);
        if (n > 1) response[1] = pid;
        double value = 12345.0;
        assert(!obd_decode_param(param, response, n, &value) && value == 12345.0);
        free(response);
    }
}

int main(void)
{
    @CASES@
    return 0;
}
"""


def c_name(*parts):
    return "OBD_PARAM_" + "_".join(parts).upper().replace(".", "_")


def firmware_cases(definitions):
    """Llamadas de C que comprueban todos los ejemplos de estas definiciones."""
    requests = [(d["service"], d["pid"]) for d in definitions]
    lines = []
    for d in definitions:
        echo = f"{int(d['service'], 16) + 0x40:02X}{d['pid']}"
        fields = d.get("fields", [None])
        only_one = requests.count((d["service"], d["pid"])) == 1 and len(fields) == 1
        for field in fields:
            name = c_name(d["id"], field["key"]) if field else c_name(d["id"])
            for example in d["examples"]:
                value = example["value"][field["key"]] if field else example["value"]
                lines.append(f'check({name}, "{echo}{example["data"]}", {float(value)!r}, '
                             f'{str(only_one).lower()});')
            lines.append(f"check_short({name}, 0x{d['service']}, 0x{d['pid']}, "
                         f"{1 + d.get('start', 0) + d['bytes']});")
    return lines


def check_decoder(paths):
    """Genera la tabla con estos catálogos, compila obd.c y decodifica sus ejemplos."""
    definitions = [d for p in paths for d in json.loads(Path(p).read_text(encoding="utf-8"))["query"]]
    cases = firmware_cases(definitions)
    core = ROOT / "firmware" / "components" / "obd"
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        generate(tmp, paths)
        (tmp / "harness.c").write_text(HARNESS.replace("@CASES@", "\n    ".join(cases)), encoding="utf-8")
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror", "-pedantic", "-g",
                        "-fsanitize=address,undefined", "-fno-sanitize-recover=all", f"-I{core / 'include'}",
                        f"-I{tmp}", str(tmp / "harness.c"), str(tmp / "obd_params.c"), str(core / "src" / "obd.c"),
                        str(core / "src" / "obd_policy.c"), "-lm", "-o", str(tmp / "harness")], check=True)
        subprocess.run([str(tmp / "harness")], check=True, timeout=60)
    return sum(len(d["examples"]) for d in definitions)


def generate(out_dir, paths=(), expect_error=None):
    result = subprocess.run([sys.executable, "-I", str(ROOT / "tools" / "gen_params.py"), str(out_dir),
                             *map(str, paths)], capture_output=True, text=True)
    if expect_error is None:
        if result.returncode != 0:
            fail(f"gen_params: {result.stderr}")
    elif result.returncode == 0 or expect_error not in result.stderr or "Traceback" in result.stderr:
        fail(f"gen_params debía fallar con {expect_error!r}: {result.returncode} {result.stderr}")


def check_firmware_decoder():
    standards = sorted((ROOT / "vehicle-db" / "standards").glob("*.json"))
    total = check_decoder(standards)

    # Un parámetro nuevo solo necesita el JSON: con y sin signo, al final de la respuesta, de
    # 4 bytes, dos en el mismo PID y de bits.
    new = [
        edit(RPM, id="test.linear", unit="°C", pid="EF", bytes=1, scale=1, offset=-40, min=-40, max=215,
             examples=[{"data": "28", "value": 0}, {"data": "00", "value": -40}]),
        edit(RPM, id="test.signed", unit="%", pid="F0", signed=True, start=1, bytes=1, scale=0.5, min=-64, max=63.5,
             examples=[{"data": "0080", "value": -64}, {"data": "FF7F", "value": 63.5}, {"data": "00FF", "value": -0.5}]),
        edit(RPM, id="engine.fuel_rate", unit="g/s", pid="F0", start=2, bytes=4, scale=1, max=4294967295,
             examples=[{"data": "0000FFFFFFFF", "value": 4294967295}, {"data": "FFFF00000001", "value": 1}]),
        edit(RPM, id="engine.torque", unit="%", pid="F1", signed=True, bytes=4, scale=1, offset=-1, min=-2147483649,
             max=2147483646, examples=[{"data": "80000000", "value": -2147483649}, {"data": "7FFFFFFF", "value": 2147483646},
                                       {"data": "FFFFFFFF", "value": -2}]),
        edit(load_valid("bitfield")["query"][0], id="test.bits", pid="F2", start=1, fields=[
            {"key": "mil", "name": "MIL", "byte": 0, "bit": 7},
            {"key": "dtc_count", "name": "DTC", "byte": 0, "bit": 0, "width": 7},
            {"key": "last", "name": "Último byte", "byte": 3, "bit": 1, "width": 3}],
            examples=[{"data": "FF8307650E", "value": {"mil": True, "dtc_count": 3, "last": 7}},
                      {"data": "FF7F0000F1", "value": {"mil": False, "dtc_count": 127, "last": 0}}]),
        edit(load_valid("bitfield")["query"][0], id="obd.single_bit", pid="F3", bytes=1,
             fields=[{"key": "on", "name": "Un solo campo", "byte": 0, "bit": 4}],
             examples=[{"data": "10", "value": {"on": True}}, {"data": "EF", "value": {"on": False}}]),
        edit(RPM, id="freeze.rpm", service="02", start=1, examples=[{"data": "001AF8", "value": 1726}]),
    ]
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        path = tmp / "nuevo.json"
        path.write_text(json.dumps(catalog(new)), encoding="utf-8")
        errors = vehicle_db.check_files([path])[path]
        if errors:
            fail(f"catálogo nuevo: {errors}")
        check_decoder([*standards, path])
        check_generator(tmp, path)
    return total


def check_generator(tmp, path):
    out = tmp / "salida"
    files = [out / "obd_params.h", out / "obd_params.c"]
    # Sin cambios no reescribe (los sketches no se recompilan) y la salida es la misma.
    generate(out, [path])
    for file in files:
        os.utime(file, (1, 1))
    generate(out, [path])
    if any(file.stat().st_mtime != 1 for file in files):
        fail("gen_params reescribió archivos sin cambios")
    generate(out)
    if any(file.stat().st_mtime == 1 for file in files):
        fail("gen_params no actualizó los archivos")
    if '"engine.rpm"' not in files[1].read_text(encoding="utf-8"):
        fail("la tabla debe llevar el ID de cada parámetro")
    if "OBD_PARAM_ENGINE_RPM" not in files[0].read_text(encoding="utf-8"):
        fail("sin argumentos, gen_params debe leer vehicle-db/standards")

    # Lo que no se sabe generar es un error, nunca se omite.
    little = load_valid("broadcast")["broadcast"][0]
    bitfield = load_valid("bitfield")["query"][0]
    field = bitfield["fields"][0]
    cases = [
        ("difusión", catalog([RPM], broadcast=[little]), "'broadcast'"),
        ("adaptador", catalog([ATRV]), "source 'adapter'"),
        ("ampliado", catalog([enhanced_definition()]), "source 'enhanced'"),
        ("otro decode", catalog([edit(RPM, decode="tabla")]), "decode 'tabla'"),
        ("campo desconocido", catalog([edit(RPM, factor=2)]), "factor"),
        ("did", catalog([edit(RPM, did="F40C")]), "did"),
        ("DID de otro PID", catalog([edit(RPM, did_j1979_2="F40D")]), "did_j1979_2"),
        ("sin escala", catalog([edit(RPM, scale=None)]), "scale"),
        ("sin pid", catalog([edit(RPM, pid=None)]), "pid"),
        ("hex inválido", catalog([edit(RPM, pid="ZZ")]), "ZZ"),
        ("demasiados bytes", catalog([edit(RPM, bytes=5)]), "bytes"),
        ("campo fuera de los bytes", catalog([edit(bitfield, bytes=2, fields=[dict(field, byte=2)])]), "mil"),
        ("servicio 04", catalog([edit(RPM, service="04")]), "service '04'"),
        ("servicio de DTC", catalog([edit(RPM, service="03")]), "service '03'"),
        ("dirección física", catalog([edit(RPM, address="7E0")]), "address '7E0'"),
        ("hex con prefijo", catalog([edit(RPM, pid="0x0C")]), "pid '0x0C'"),
        ("campo de bits desconocido", catalog([RPM, edit(bitfield, fields=[dict(field, scale=2)])]), "scale"),
        ("bitfield sin campos", catalog([RPM, edit(bitfield, fields=[])]), "fields"),
        ("signed de texto", catalog([edit(RPM, signed="false")]), "signed"),
        ("escala de texto", catalog([edit(RPM, scale="0.25")]), "scale"),
        ("escala bool", catalog([edit(RPM, scale=True)]), "scale"),
        ("escala infinita", catalog([edit(RPM, scale=float("inf"))]), "scale"),
        ("offset nan", catalog([edit(RPM, offset=float("nan"))]), "offset"),
        ("id inválido en C", catalog([edit(RPM, id="engine.rpm-max")]), "engine.rpm-max"),
        ("id reservado", catalog([edit(RPM, id="count")]), "count"),
        ("clave inválida en C", catalog([edit(bitfield, fields=[dict(field, key="a b")])]), "a b"),
        ("mismo nombre en C", catalog([RPM, edit(RPM, id="engine.a.b"), edit(RPM, id="engine.a_b")]),
         "OBD_PARAM_ENGINE_A_B"),
        ("sin parámetros", catalog([]), "sin parámetros"),
        ("no es un catálogo", [], "no es un catálogo"),
        ("otro formato", dict(catalog([RPM]), format="otro"), "no es un catálogo"),
        ("versión nueva", dict(catalog([RPM]), version=2), "versión"),
    ]
    for name, document, needle in cases:
        bad = tmp / "malo.json"
        bad.write_text(json.dumps(document), encoding="utf-8")
        generate(tmp / f"error {name}", [bad], expect_error=needle)
        if (tmp / f"error {name}").exists():
            fail(f"gen_params escribió una tabla pese al error ({name})")
    bad.write_text("{", encoding="utf-8")
    generate(tmp / "error json", [bad], expect_error="malo.json")


def main():
    check_catalog()
    invalid = check_fixtures()
    check_policy()
    cases = check_firmware_decoder()
    print(f"vehicle-db: catálogo válido, {invalid} definiciones inválidas rechazadas, "
          f"{cases} ejemplos iguales en el firmware")


if __name__ == "__main__":
    main()
