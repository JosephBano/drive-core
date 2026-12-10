import json
import tempfile
import unittest
from pathlib import Path

from check_contracts import ROOT, catalog_param_ids, jsonl_records, load_validator, validate_trip


class TripContracts(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.sessions = load_validator("session-v1")
        cls.samples = load_validator("telemetry-v3")
        fixture = ROOT / "tests/fixtures/telemetry-v3/can.jsonl"
        cls.session, cls.sample, *_ = (record for _, record in jsonl_records(fixture))

    def test_shared_definitions(self):
        status = load_validator("sync-status-v1").schema["properties"]
        vehicle = self.sessions.schema["properties"]["vehicle"]["properties"]
        self.assertCountEqual(vehicle["protocol"]["enum"], status["protocol"]["enum"])
        path = ROOT / "vehicle-db/schema/parameter-v1.schema.json"
        catalog = json.loads(path.read_text(encoding="utf-8"))
        params = self.samples.schema["properties"]["params"]
        self.assertEqual(params["propertyNames"]["pattern"], catalog["$defs"]["id"]["pattern"])

    def test_invalid_sessions(self):
        vehicle = self.session["vehicle"]
        changes = [
            {"extra": 1}, {"vehicle": vehicle | {"extra": 1}},
            {"vehicle": {"protocol": "auto"}},
            *({"vehicle": {"vin": vin}} for vin in
              ("I" * 17, "O" * 17, "Q" * 17, "a" * 17, "1" * 16, "1" * 18)),
            *({"supported_pids": ids} for ids in
              (["01:0C"] * 2, ["0C"], ["01:00"], ["01:20"], ["22:0C"], ["01:F40C"])),
            *({"trip_id": tid} for tid in ("a" * 32, "..", "a/b", "a b", "a\n")),
            *({"vehicle": {"profile": {"id": pid, "version": 1}}} for pid in
              ("../evil", "   ", "car", "a/" + "b" * 64)),
        ]
        for change in changes:
            with self.subTest(change=change):
                self.assertFalse(self.sessions.is_valid(self.session | change))

    def test_discovery(self):
        session = self.session.copy()
        session.pop("supported_pids", None)
        for change in ({}, {"supported_pids": []}, {"supported_pids": ["01:0C", "22:F40C"]}):
            with self.subTest(change=change):
                self.assertTrue(self.sessions.is_valid(session | change))

    def test_invalid_samples(self):
        changes = [
            {"extra": 1}, {"dtcs": ["P0118"] * 2},
            *({"gnss": fix} for fix in (
                {"valid": True}, {"valid": True, "lat": 0}, {"valid": True, "lon": 0},
                *({"valid": False, key: 0} for key in ("lat", "lon", "speed_kmh", "extra")))),
            *({"params": {"engine.rpm": entry}} for entry in (
                None, {"v": None, "src": "j1979"}, {"v": True, "src": "j1979"},
                {"v": 1, "src": "obd2"}, {"v": 1, "src": "j1979", "extra": 1})),
        ]
        for change in changes:
            with self.subTest(change=change):
                self.assertFalse(self.samples.is_valid(self.sample | change))

    def test_invalid_trip_files(self):
        ids = catalog_param_ids()
        bad_trips = [
            ([self.sample], ":1"), ([self.session, self.session], ":2"),
            ([self.session], "falta una muestra"),
        ]
        for key in ("engine.inexistente", "obd.monitor_status"):
            sample = self.sample | {"params": {key: {"v": 1, "src": "j1979"}}}
            bad_trips.append(([self.session, sample], "IDs ausentes"))
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "trip.jsonl"
            for records, message in bad_trips:
                with self.subTest(records=records):
                    path.write_text("\n".join(map(json.dumps, records)), encoding="utf-8")
                    with self.assertRaisesRegex(SystemExit, message):
                        validate_trip(path, self.sessions, self.samples, ids)

    def test_non_json_numbers(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "invalid.jsonl"
            for token in ("NaN", "Infinity", "-Infinity"):
                with self.subTest(token=token):
                    path.write_text('{"v": ' + token + '}', encoding="utf-8")
                    with self.assertRaisesRegex(SystemExit, ":1"):
                        list(jsonl_records(path))


if __name__ == "__main__":
    unittest.main()
