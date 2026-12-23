#!/usr/bin/env python3
"""Resume una captura de intercambios con el ELM327 (M3.0) en Markdown.

    python3 tools/capture_report.py capture-<viaje>.jsonl [capture-<viaje>-002.jsonl ...]

La salida se pega en el reporte del vehículo (docs/vehiculos.md). La captura puede contener
el VIN; el reporte solo dice si el vehículo lo informa.
"""

import argparse
import json
import math
import re
import statistics
import sys
from collections import Counter, defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CATALOG = ROOT / "vehicle-db" / "standards"

# Los de firmware/components/elm327/src/elm327_capture.c.
STATUSES = {
    "ok", "empty", "no_data", "stopped", "unable_to_connect", "bus_error",
    "unknown_command", "format", "overflow", "no_response",
}

# Código de ATDPN → identificador de firmware/components/obd/src/obd_protocol.c.
PROTOCOLS = {
    "1": "sae-j1850-pwm",
    "2": "sae-j1850-vpw",
    "3": "iso9141-2",
    "4": "iso14230-4-kwp-5baud",
    "5": "iso14230-4-kwp-fast",
    "6": "iso15765-4-can-11-500",
    "7": "iso15765-4-can-29-500",
    "8": "iso15765-4-can-11-250",
    "9": "iso15765-4-can-29-250",
    "A": "sae-j1939",
    "B": "user1-can",
    "C": "user2-can",
}


class NoExchanges(ValueError):
    """Ninguna línea de la captura es un intercambio."""


# ---- Lectura ----


def valid(entry):
    return (
        isinstance(entry, dict)
        and all(type(entry.get(key)) is int and entry[key] >= 0 for key in ("uptime_ms", "latency_ms"))
        and all(isinstance(entry.get(key), str) for key in ("tx", "rx", "status"))
        and entry["status"] in STATUSES
    )


def load(path):
    """Intercambios de un archivo y cuántas líneas no se pudieron leer."""
    entries, unreadable = [], 0
    for line in path.read_text(encoding="utf-8", errors="replace").split("\n"):
        if not line.strip():
            continue
        try:
            entry = json.loads(line)
        except ValueError:
            entry = None
        if valid(entry):
            entries.append(entry)
        else:
            unreadable += 1
    return entries, unreadable


def segments(entries):
    """Tramos sin reinicios: el reloj nunca retrocede."""
    parts = []
    for entry in entries:
        if not parts or entry["uptime_ms"] < parts[-1][-1]["uptime_ms"]:
            parts.append([])
        parts[-1].append(entry)
    return parts


# ---- Respuestas con cabeceras (ATH1), como elm327_reply.c ----


def parse_line(line):
    """(ECU, datos) de una línea, o None. En CAN, solo tramas únicas o la primera de varias."""
    digits = re.sub(r"\s", "", line).upper()
    if not re.fullmatch(r"[0-9A-F]+", digits):
        return None
    if len(digits) % 2:
        return can_frame(digits[:3], bytes.fromhex(digits[3:]))
    data = bytes.fromhex(digits)
    if len(data) > 4 and data[:3] == b"\x18\xda\xf1":
        return can_frame(digits[:8], data[4:])
    kwp = len(data) > 4 and data[0] & 0x80 and data[1] == 0xF1 and data[0] & 0x3F == len(data) - 4
    legacy = len(data) > 4 and data[0] in (0x48, 0x41) and data[1] == 0x6B
    return (f"{data[2]:02X}", data[3:-1]) if kwp or legacy else None


def can_frame(ecu, data):
    if not data:
        return None
    kind, length = data[0] >> 4, data[0] & 0x0F
    if kind == 0 and 0 < length < len(data):
        return ecu, data[1 : 1 + length]
    return (ecu, data[2:]) if kind == 1 else None


def frames(entry):
    if entry["status"] != "ok":
        return []
    lines = re.split(r"[\r\n>]+", entry["rx"])
    return [frame for frame in map(parse_line, lines) if frame]


def is_obd(entry):
    return re.fullmatch(r"(?:[0-9A-Fa-f]{2})+", entry["tx"]) is not None


# ---- Secciones ----


def decimal(value, digits):
    return f"{value:.{digits}f}".replace(".", ",")


def duration_text(milliseconds):
    minutes, seconds = divmod(round(milliseconds / 1000), 60)
    return f"{minutes} min {seconds} s" if minutes else f"{seconds} s"


def capture_section(paths, entries, parts, unreadable):
    total = sum(part[-1]["uptime_ms"] - part[0]["uptime_ms"] for part in parts)
    lines = [
        "## Captura",
        "- Archivos: " + ", ".join(f"`{path.name}`" for path in paths),
        f"- Intercambios: {len(entries)}",
        f"- Duración: {duration_text(total)}",
    ]
    if unreadable:
        lines.append(f"- {unreadable} " + ("línea ilegible" if unreadable == 1 else "líneas ilegibles"))
    return lines


def adapter_name(entries):
    for entry in reversed(entries):
        if entry["tx"].upper() in ("ATI", "ATZ") and entry["status"] == "ok":
            match = re.search(r"ELM327[^\r\n>]*", entry["rx"])
            if match:
                return re.sub(r"[^\x20-\x7E]|[|`<\[\]]", "?", match.group()).strip()
    return "no disponible"


def protocol(entries):
    for entry in reversed(entries):
        match = re.match(r"\s*(A?([1-9A-C]))\s*>", entry["rx"].upper())
        if entry["tx"].upper() == "ATDPN" and entry["status"] == "ok" and match:
            return f"`{match.group(1)}` · {PROTOCOLS[match.group(2)]}"
    return "no disponible"


def vin_available(entries):
    queries = [entry for entry in entries if entry["tx"] == "0902"]
    if not queries:
        return "no consultado"
    found = any(data.startswith(b"\x49\x02") for entry in queries for _, data in frames(entry))
    return "sí" if found else "no"


def identification_section(entries):
    return [
        "## Identificación",
        f"- Adaptador: {adapter_name(entries)}",
        f"- Protocolo detectado (ATDPN): {protocol(entries)}",
        f"- VIN disponible: {vin_available(entries)}",
    ]


def supported_masks(entries):
    """{ECU: {base: máscara de 4 bytes}} de las respuestas a 01 00, 01 20..."""
    masks = defaultdict(dict)
    for entry in entries:
        match = re.fullmatch(r"01([02468ACE]0)", entry["tx"].upper())
        if not match:
            continue
        base = int(match.group(1), 16)
        for ecu, data in frames(entry):
            if len(data) == 6 and data[:2] == bytes([0x41, base]):
                masks[ecu][base] = data[2:]
    return masks


def supported_pids(masks):
    """PIDs de una ECU, sin los que solo anuncian la máscara siguiente."""
    pids = []
    for base, mask in sorted(masks.items()):
        bits = int.from_bytes(mask, "big")
        pids += [base + n for n in range(1, 0x20) if bits >> (0x20 - n) & 1]
    return pids


def pid_names():
    names = defaultdict(list)
    for path in sorted(CATALOG.glob("*.json")):
        for item in json.loads(path.read_text(encoding="utf-8")).get("query", []):
            if item.get("service") == "01" and "pid" in item:
                names[int(item["pid"], 16)].append(item["name"])
    return names


def pids_section(entries):
    lines = ["## PIDs soportados (servicio 01)"]
    all_masks = supported_masks(entries)
    if not all_masks:
        return [*lines, "", "Sin datos: ninguna ECU respondió a las máscaras."]
    names = pid_names()
    for ecu, masks in sorted(all_masks.items()):
        lines += ["", f"### ECU {ecu}"]
        lines += [f"- Máscara `{base:02X}`: `{mask.hex(' ').upper()}`" for base, mask in sorted(masks.items())]
        lines += ["", "| PID | Parámetro de DriveCore |", "| --- | --- |"]
        lines += [f"| `{pid:02X}` | {' · '.join(names[pid]) or '—'} |" for pid in supported_pids(masks)]
    return lines


def is_error(entry):
    return entry["status"] not in ("ok", "no_data")


def request_row(tx, entries):
    # Sin respuesta, la "latencia" es el tiempo de espera agotado.
    times = sorted(entry["latency_ms"] for entry in entries if entry["status"] != "no_response")
    if times:
        p95 = times[math.ceil(0.95 * len(times)) - 1]
        latency = f"{statistics.median(times):.0f} | {p95} | {times[-1]}"
    else:
        latency = "— | — | —"
    no_data = sum(entry["status"] == "no_data" for entry in entries)
    errors = sum(is_error(entry) for entry in entries)
    return f"| `{tx}` | {len(entries)} | {latency} | {no_data} | {errors} |"


def requests_section(entries):
    groups = defaultdict(list)
    for entry in entries:
        if is_obd(entry):
            groups[entry["tx"].upper()].append(entry)
    if not groups:
        return ["## Solicitudes", "", "Sin datos: no hay solicitudes al vehículo."]
    return [
        "## Solicitudes",
        "",
        "| Solicitud | N | Mediana (ms) | p95 (ms) | Máx. (ms) | `NO DATA` | Errores |",
        "| --- | --- | --- | --- | --- | --- | --- |",
        *(request_row(tx, group) for tx, group in sorted(groups.items())),
    ]


def is_rpm(entry):
    return entry["tx"].upper() == "010C" and any(data.startswith(b"\x41\x0c") for _, data in frames(entry))


def rpm_samples(parts):
    """Muestras de RPM y su cadencia: cada muestra del firmware pide RPM una vez."""
    count = intervals = span = 0
    for part in parts:
        times = [entry["uptime_ms"] for entry in part if is_rpm(entry)]
        count += len(times)
        if len(times) > 1:
            intervals += len(times) - 1
            span += times[-1] - times[0]
    if span == 0:
        return str(count)
    return f"{count} ({decimal(1000 * intervals / span, 2)} por segundo)"


def quality_section(entries, parts):
    requests = [entry for entry in entries if is_obd(entry)]
    no_data = sum(entry["status"] == "no_data" for entry in requests)
    rate = f" ({decimal(100 * no_data / len(requests), 1)} %)" if requests else ""
    negative = sum(any(data[:1] == b"\x7f" for _, data in frames(entry)) for entry in requests)
    errors = Counter(entry["status"] for entry in entries if is_error(entry))
    lines = [
        "## Calidad",
        f"- `NO DATA`: {no_data} de {len(requests)}{rate}",
        f"- Respuestas negativas (`7F`): {negative}",
        f"- Muestras de RPM: {rpm_samples(parts)}",
    ]
    if not errors:
        return [*lines, "- Errores: ninguno"]
    lines.append("- Errores, con los comandos AT incluidos:")
    return lines + [f"  - `{status}`: {count}" for status, count in errors.most_common()]


def report(paths):
    paths = [Path(path) for path in paths]
    entries, parts, unreadable = [], [], 0
    for path in paths:
        loaded, bad = load(path)
        entries += loaded
        parts += segments(loaded)
        unreadable += bad
    if not entries:
        raise NoExchanges("la captura no tiene intercambios válidos")
    sections = [
        capture_section(paths, entries, parts, unreadable),
        identification_section(entries),
        pids_section(entries),
        requests_section(entries),
        quality_section(entries, parts),
    ]
    return "\n\n".join("\n".join(section) for section in sections) + "\n"


def main(argv):
    parser = argparse.ArgumentParser(description="Resume una captura del ELM327 en Markdown.")
    parser.add_argument(
        "captures", nargs="+", type=Path, metavar="captura",
        help="archivos dentro del directorio de trabajo, en orden",
    )
    args = parser.parse_args(argv)
    try:
        directory = Path.cwd()
        captures = [path.resolve(strict=True) for path in args.captures]
        if any(not path.is_relative_to(directory) or not path.is_file() for path in captures):
            raise OSError("cada captura debe ser un archivo dentro del directorio de trabajo")
        print(report(captures), end="")
    except NoExchanges as error:
        print(f"Error: {error}", file=sys.stderr)
        return 1
    except OSError as error:
        print(f"Error: {error}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
