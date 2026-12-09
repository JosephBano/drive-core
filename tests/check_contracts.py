import argparse
import json
import sqlite3
from pathlib import Path

from jsonschema import Draft202012Validator

ROOT = Path(__file__).resolve().parents[1]


def validate_jsonl(contract, path):
    schema = json.loads((ROOT / "contracts" / f"{contract}.schema.json").read_text())
    Draft202012Validator.check_schema(schema)
    validator = Draft202012Validator(schema)
    lines = path.read_text().splitlines()
    if not lines:
        raise SystemExit(f"{path}: se esperaba al menos un documento JSON")

    for number, line in enumerate(lines, 1):
        try:
            document = json.loads(line)
        except ValueError as error:
            raise SystemExit(f"{path}:{number}: {error}") from error
        error = next(validator.iter_errors(document), None)
        if error is not None:
            raise SystemExit(f"{path}:{number} ({contract} {error.json_path}): {error.message}")


def validate_sqlite():
    schema = (ROOT / "mobile/src/storage/schema.sql").read_text()
    with sqlite3.connect(":memory:") as db:
        db.execute("PRAGMA foreign_keys = ON")
        # La inicialización se puede repetir al reabrir la app.
        db.executescript(schema)
        db.executescript(schema)
        db.execute("INSERT INTO trips (trip_id, device_id) VALUES ('trip', 'esp32')")
        sample = """
            INSERT INTO telemetry_samples (trip_id, sequence, version, source, rpm, speed_kmh, coolant_c)
            VALUES ('trip', 0, 1, 'simulated', 800, 0, 70)
        """
        db.execute(sample)
        db.execute("INSERT INTO dtc_events (trip_id, sequence, code) VALUES ('trip', 0, 'P0133')")
        # v2: battery_v es opcional (adaptadores sin ATRV); la muestra v1 queda sin voltaje.
        db.execute("""
            INSERT INTO telemetry_samples (trip_id, sequence, version, source, rpm, speed_kmh, coolant_c, battery_v)
            VALUES ('trip', 1, 2, 'obd2', 805.5, 0, 90, 12.4)
        """)
        voltages = db.execute("SELECT battery_v FROM telemetry_samples ORDER BY sequence").fetchall()
        if voltages != [(None,), (12.4,)]:
            raise RuntimeError(f"SQLite no conserva battery_v (o su ausencia): {voltages}")
        try:
            db.execute(sample)
        except sqlite3.IntegrityError as error:
            if error.sqlite_errorcode != sqlite3.SQLITE_CONSTRAINT_PRIMARYKEY:
                raise
        else:
            raise RuntimeError("SQLite permitió dos muestras con la misma secuencia del viaje")

        db.execute("DELETE FROM trips WHERE trip_id = 'trip'")
        for table in ("telemetry_samples", "dtc_events"):
            if db.execute(f"SELECT COUNT(*) FROM {table}").fetchone() != (0,):
                raise RuntimeError(f"SQLite no eliminó las filas asociadas de {table}")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("telemetry_v1", type=Path)
    parser.add_argument("telemetry_v2", type=Path)
    parser.add_argument("sync_status_v1", type=Path)
    args = parser.parse_args()

    validate_jsonl("telemetry-v1", args.telemetry_v1)
    # Salida v2 del productor en C y ejemplos del contrato (GNSS sin fix, origen obd2).
    validate_jsonl("telemetry-v2", args.telemetry_v2)
    validate_jsonl("telemetry-v2", ROOT / "tests/fixtures/telemetry-v2.jsonl")
    validate_jsonl("sync-status-v1", args.sync_status_v1)
    validate_sqlite()
    print("Contratos JSON y esquema SQLite verificados")


if __name__ == "__main__":
    main()
