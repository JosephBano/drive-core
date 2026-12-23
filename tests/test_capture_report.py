import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import capture_report

FAKE_VIN = "1DRVC0RE000000001"  # el de tests/elm327_fake.h
AVEO_PIDS = "01 03 04 05 06 07 0B 0C 0D 0E 0F 11 13 14 15 1C 21 22".split()


def kwp(*payloads, ecu=0x11):
    lines = []
    for payload in payloads:
        data = bytes.fromhex(payload)
        frame = bytes([0x80 | len(data), 0xF1, ecu]) + data
        lines.append((frame + bytes([sum(frame) & 0xFF])).hex().upper())
    return "\r".join(lines) + "\r\r>"


def exchange(tx, rx, status="ok", uptime=1000, latency=100):
    return {"uptime_ms": uptime, "latency_ms": latency, "tx": tx, "rx": rx, "status": status}


class CaptureReport(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)

    def write(self, *lines, name="capture.jsonl"):
        path = self.folder / name
        path.write_text(
            "".join(line if isinstance(line, str) else json.dumps(line) + "\n" for line in lines),
            encoding="utf-8",
        )
        return path

    def report(self, *lines):
        return capture_report.report([self.write(*lines)])

    def pids(self, text, ecu):
        section = text.split(f"### ECU {ecu}\n", 1)[1].split("\n#", 1)[0]
        return [line.split("`")[1] for line in section.splitlines() if line.startswith("| `")]

    def main(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.chdir(self.folder), contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = capture_report.main([str(arg) for arg in args])
        return code, out.getvalue(), err.getvalue()

    def test_supported_pids_of_the_aveo(self):
        text = self.report(
            exchange("0100", "SEARCHING...\r" + kwp("4100BE3EB811")),
            exchange("0120", kwp("4120C0000000")),
        )
        self.assertEqual(self.pids(text, "11"), AVEO_PIDS)
        self.assertIn("| `0C` | Régimen del motor |", text)
        self.assertIn("- Máscara `00`: `BE 3E B8 11`", text)
        self.assertIn("- Máscara `20`: `C0 00 00 00`", text)

    def test_each_can_ecu_is_listed_apart(self):
        text = self.report(
            exchange("0100", "7E8064100BE3EB811\r7E906410080000000\r\r>"),
            exchange("0100", "18DAF11006410000080000\r\r>"),
        )
        self.assertIn("0C", self.pids(text, "7E8"))
        self.assertEqual(self.pids(text, "7E9"), ["01"])
        self.assertEqual(self.pids(text, "18DAF110"), ["0D"])

    def test_masks_come_only_from_their_own_request(self):
        # Una respuesta tardía a otra solicitud, o incompleta, no es una máscara.
        text = self.report(
            exchange("0100", kwp("4120FFFFFFFF")),
            exchange("0100", kwp("4100BE")),
            exchange("010C", kwp("410C0C96")),
        )
        self.assertIn("Sin datos", text)

    def test_unreadable_lines_are_counted(self):
        good = exchange("010C", kwp("410C0C96"))
        cut = json.dumps(good)[:40]  # corte de energía al escribir
        text = self.report(good, cut)
        self.assertIn("1 línea ilegible", text)
        self.assertIn("| `010C` | 1 |", text)
        bad = [
            "[]\n", "null\n", "{}\n", "\x00\x01\n",
            {**good, "uptime_ms": "1"}, {**good, "latency_ms": -1}, {**good, "uptime_ms": True},
            {**good, "rx": None}, {**good, "status": "raro"},
        ]
        self.assertIn(f"{len(bad)} líneas ilegibles", self.report(good, *bad))

    def test_vehicle_that_never_answers(self):
        text = self.report(
            exchange("ATZ", "\r\rELM327 v2.3\r\r>"),
            exchange("0100", "SEARCHING...\rUNABLE TO CONNECT\r\r>", "unable_to_connect"),
            exchange("0100", "", "no_response", latency=20000),
        )
        self.assertIn("Adaptador: ELM327 v2.3", text)
        self.assertIn("Protocolo detectado (ATDPN): no disponible", text)
        self.assertIn("VIN disponible: no consultado", text)
        self.assertIn("Sin datos", text)
        self.assertIn("`unable_to_connect`: 1", text)
        self.assertIn("`no_response`: 1", text)
        self.assertIn("Muestras de RPM: 0", text)

    def test_latency_and_no_data(self):
        text = self.report(
            exchange("010C", kwp("410C0C96"), latency=100, uptime=0),
            exchange("010C", kwp("410C0C96"), latency=300, uptime=1000),
            exchange("010C", "NO DATA\r\r>", "no_data", latency=200, uptime=2000),
            exchange("010C", kwp("7F0112"), latency=400, uptime=4000),
        )
        self.assertIn("| `010C` | 4 | 250 | 400 | 400 | 1 | 0 |", text)
        self.assertIn("`NO DATA`: 1 de 4 (25,0 %)", text)
        self.assertIn("Respuestas negativas (`7F`): 1", text)
        self.assertIn("Errores: ninguno", text)

    def test_timeouts_do_not_distort_latency(self):
        text = self.report(
            exchange("010D", kwp("410D00"), latency=100),
            exchange("010D", "", "no_response", latency=5000),
        )
        self.assertIn("| `010D` | 2 | 100 | 100 | 100 | 0 | 1 |", text)

    def test_sample_rate_ignores_reboots(self):
        first = [exchange("010C", kwp("410C0C96"), uptime=1000 * n) for n in range(11)]
        text = self.report(*first, *first)  # el reloj vuelve a empezar
        self.assertIn("Muestras de RPM: 22 (1,00 por segundo)", text)
        self.assertIn("Duración: 20 s", text)

    def test_protocol(self):
        text = self.report(exchange("ATDPN", "?\r\r>", "unknown_command"),
                           exchange("ATDPN", "A6\r\r>"))
        self.assertIn("Protocolo detectado (ATDPN): `A6` · iso15765-4-can-11-500", text)

    def test_vin_is_never_printed(self):
        vin = FAKE_VIN.encode().hex().upper()
        line = kwp("490201000000" + vin[:2], *(f"4902{n + 2:02X}" + vin[2 + 8 * n : 10 + 8 * n] for n in range(4)))
        can = f"7E81014490201{vin[:6]}\r7E821{vin[6:20]}\r7E822{vin[20:]}\r\r>"
        for rx in (line, can):
            text = self.report(exchange("0902", rx), exchange("ATI", "ELM327 v1.5\r\r>"))
            self.assertIn("VIN disponible: sí", text)
            self.assertNotIn(FAKE_VIN, text)
            self.assertNotIn(vin, text.replace(" ", ""))
            for start in range(0, len(vin) - 8, 2):
                self.assertNotIn(vin[start : start + 8], text.replace(" ", ""))
        text = self.report(exchange("0902", "NO DATA\r\r>", "no_data"))
        self.assertIn("VIN disponible: no\n", text)

    def test_adapter_text_cannot_break_the_markdown(self):
        text = self.report(exchange("ATI", "ELM327 | `x`\x07\r\r>"))
        self.assertIn("Adaptador: ELM327 ? ?x??\n", text)

    def test_exit_codes(self):
        good = self.write(exchange("010C", kwp("410C0C96")))
        code, out, _ = self.main(good)
        self.assertEqual(code, 0)
        self.assertTrue(out.startswith("## Captura\n"))
        self.assertEqual(self.main(self.write("", name="empty.jsonl"))[0], 1)
        self.assertEqual(self.main(self.folder / "no-existe.jsonl")[0], 2)
        with self.assertRaises(SystemExit) as caught:
            self.main()
        self.assertEqual(caught.exception.code, 2)

    def test_several_parts(self):
        first = self.write(exchange("0100", kwp("4100BE3EB811")), name="a.jsonl")
        second = self.write(exchange("0120", kwp("4120C0000000"), uptime=5000), name="b.jsonl")
        code, out, _ = self.main(first, second)
        self.assertEqual(code, 0)
        self.assertEqual(self.pids(out, "11"), AVEO_PIDS)
        self.assertIn("`a.jsonl`, `b.jsonl`", out)

    def test_cli_only_reads_captures_inside_its_working_directory(self):
        with tempfile.TemporaryDirectory() as outside_dir:
            outside = Path(outside_dir) / "capture.jsonl"
            outside.write_text(json.dumps(exchange("010C", kwp("410C0C96"))) + "\n", encoding="utf-8")
            link = self.folder / "outside.jsonl"
            link.symlink_to(outside)
            for path in (outside, link):
                with self.subTest(path=path):
                    code, out, _ = self.main(path)
                    self.assertEqual(code, 2)
                    self.assertEqual(out, "")


if __name__ == "__main__":
    unittest.main()
