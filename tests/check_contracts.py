import argparse
import json
import sqlite3
import sys
from pathlib import Path

from jsonschema import Draft202012Validator

ROOT = Path(__file__).resolve().parents[1]

sys.path.insert(0, str(ROOT / "tools"))
from vehicle_db import catalog_files


def load_validator(contract):
    schema = json.loads((ROOT / "contracts" / f"{contract}.schema.json").read_text(encoding="utf-8"))
    Draft202012Validator.check_schema(schema)
    return Draft202012Validator(schema)


def reject_constant(token):
    raise ValueError(f"constante JSON inválida: {token}")


def jsonl_records(path):
    lines = path.read_text(encoding="utf-8").split("\n")
    if lines[-1] == "":
        lines.pop()
    if not lines:
        raise SystemExit(f"{path}: se esperaba al menos un documento JSON")

    for number, line in enumerate(lines, 1):
        try:
            document = json.loads(line, parse_constant=reject_constant)
        except ValueError as error:
            raise SystemExit(f"{path}:{number}: {error}") from error
        yield number, document


def validate_jsonl(contract, path):
    validator = load_validator(contract)
    for number, document in jsonl_records(path):
        error = next(validator.iter_errors(document), None)
        if error is not None:
            raise SystemExit(f"{path}:{number} ({contract} {error.json_path}): {error.message}")


def catalog_param_ids():
    ids = set()
    for path in catalog_files():
        catalog = json.loads(path.read_text(encoding="utf-8"))
        for section in ("query", "broadcast"):
            for entry in catalog.get(section, []):
                if entry.get("decode") == "bitfield":
                    ids.update(f"{entry['id']}.{field['key']}" for field in entry["fields"])
                else:
                    ids.add(entry["id"])
    return ids


def validate_trip(path, sessions, samples, ids):
    for number, record in jsonl_records(path):
        validator = sessions if number == 1 else samples
        error = next(validator.iter_errors(record), None)
        if error is not None:
            raise SystemExit(f"{path}:{number} ({error.json_path}): {error.message}")
        unknown = record.get("params", {}).keys() - ids
        if unknown:
            raise SystemExit(f"{path}:{number}: IDs ausentes de vehicle-db: {sorted(unknown)}")
    if number < 2:
        raise SystemExit(f"{path}: falta una muestra")


def validate_v3_trips(simulated):
    sessions = load_validator("session-v1")
    samples = load_validator("telemetry-v3")
    ids = catalog_param_ids()
    paths = sorted((ROOT / "tests/fixtures/telemetry-v3").glob("*.jsonl"))
    missing = {"aveo", "can", "racer"} - {path.stem for path in paths}
    if missing:
        raise SystemExit(f"Faltan viajes de prueba: {sorted(missing)}")
    for path in paths:
        validate_trip(path, sessions, samples, ids)
    validate_trip(simulated, sessions, samples, ids)
    session, *records = (record for _, record in jsonl_records(simulated))
    revision = int((ROOT / "vehicle-db/CATALOG_VERSION").read_text(encoding="utf-8"))
    if session["catalog_version"] != revision:
        raise SystemExit(f"{simulated}: revisión de catálogo incorrecta")
    if [record["sequence"] for record in records] != list(range(20)):
        raise SystemExit(f"{simulated}: se esperaban las 20 muestras en orden")
    times = [record["uptime_ms"] for record in records]
    if any(before >= after for before, after in zip(times, times[1:], strict=False)):
        raise SystemExit(f"{simulated}: uptime_ms no es creciente")
    expected_params = {"engine.rpm", "vehicle.speed", "engine.coolant_temp", "vehicle.battery_voltage"}
    for record in records:
        params = record["params"]
        if params.keys() != expected_params or any(value["src"] != "sim" for value in params.values()):
            raise SystemExit(f"{simulated}: parámetros simulados inesperados en {record['sequence']}")
    _, *lines = simulated.read_bytes().splitlines(keepends=True)
    sizes = [len(line) for line in lines]
    print(f"Simulador v3: {sum(sizes) / len(sizes):.1f} bytes por muestra de media "
          f"(mínimo {min(sizes)}, máximo {max(sizes)}, incluido LF)")


def validate_sqlite():
    paths = sorted((ROOT / "mobile/src/storage/migrations").glob("*.sql"))
    base, *updates = (path.read_text(encoding="utf-8") for path in paths)
    with sqlite3.connect(":memory:") as db:
        db.execute("PRAGMA foreign_keys = ON")
        # La primera migración se repite sobre las bases anteriores a las migraciones.
        db.executescript(base)
        db.executescript(base)
        db.execute("INSERT INTO trips (trip_id, device_id) VALUES ('trip', 'esp32')")
        sample = """
            INSERT INTO telemetry_samples (trip_id, sequence, version, source, rpm, speed_kmh, coolant_c)
            VALUES ('trip', 0, 1, 'simulated', 800, 0, 70)
        """
        db.execute(sample)
        db.execute("INSERT INTO dtc_events (trip_id, sequence, code) VALUES ('trip', 0, 'P0133')")
        db.commit()
        # Lo anterior se guardó con la versión inicial de la app y debe sobrevivir a las demás.
        for update in updates:
            db.executescript(update)
        # v3: sin campos fijos.
        db.execute("INSERT INTO telemetry_samples (trip_id, sequence, version, uptime_ms) VALUES ('trip', 2, 3, 1000)")
        db.execute("INSERT INTO telemetry_values VALUES ('trip', 2, 'engine.rpm', 812.25, 'j1979')")
        # v2: battery_v es opcional (adaptadores sin ATRV); la muestra v1 queda sin voltaje.
        db.execute("""
            INSERT INTO telemetry_samples (trip_id, sequence, version, source, rpm, speed_kmh, coolant_c, battery_v)
            VALUES ('trip', 1, 2, 'obd2', 805.5, 0, 90, 12.4)
        """)
        voltages = db.execute("SELECT battery_v FROM telemetry_samples ORDER BY sequence").fetchall()
        if voltages != [(None,), (12.4,), (None,)]:
            raise RuntimeError(f"SQLite no conserva battery_v (o su ausencia): {voltages}")
        try:
            db.execute(sample)
        except sqlite3.IntegrityError as error:
            if error.sqlite_errorcode != sqlite3.SQLITE_CONSTRAINT_PRIMARYKEY:
                raise
        else:
            raise RuntimeError("SQLite permitió dos muestras con la misma secuencia del viaje")

        db.execute("DELETE FROM trips WHERE trip_id = 'trip'")
        for table in ("telemetry_samples", "telemetry_values", "dtc_events"):
            if db.execute(f"SELECT COUNT(*) FROM {table}").fetchone() != (0,):
                raise RuntimeError(f"SQLite no eliminó las filas asociadas de {table}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("telemetry_v1", type=Path)
    parser.add_argument("telemetry_v2", type=Path)
    parser.add_argument("sync_status_v1", type=Path)
    parser.add_argument("telemetry_v3", type=Path)
    args = parser.parse_args()

    validate_jsonl("telemetry-v1", args.telemetry_v1)
    # Salida v2 del productor en C y ejemplos del contrato (GNSS sin fix, origen obd2).
    validate_jsonl("telemetry-v2", args.telemetry_v2)
    validate_jsonl("telemetry-v2", ROOT / "tests/fixtures/telemetry-v2.jsonl")
    validate_jsonl("sync-status-v1", args.sync_status_v1)
    validate_v3_trips(args.telemetry_v3)
    validate_sqlite()
    print("Contratos JSON y esquema SQLite verificados")


if __name__ == "__main__":
    main()
