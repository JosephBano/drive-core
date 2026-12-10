#!/usr/bin/env python3
"""Puente de banco: reenvía bytes entre la placa (USB) y el adaptador ELM327 (Bluetooth).

La placa corre el cliente OBD del firmware (firmware/targets/bench/bench-bridge.ino.inc) y decide todo;
este programa solo transporta bytes y registra. Con --fake responde un ELM327 simulado,
para probar la cadena sin el vehículo. Solo biblioteca estándar (Linux).

  python3 tools/elm327_bridge.py --mac AA:BB:CC:DD:EE:FF
  python3 tools/elm327_bridge.py --fake --fake-off-after 30 --fake-on-after 120

Los registros pueden contener el VIN (dato personal): por defecto quedan en build/host/.
"""

import argparse
import fcntl
import os
import select
import socket
import struct
import sys
import termios
import time

BAUD = {115200: termios.B115200, 230400: termios.B230400, 57600: termios.B57600}
FAKE_VIN = "1DRVC0RE000000001"  # ficticio, igual que tests/elm327_fake.c


def write_all(write, fileno, data, timeout=2.0):
    """Escribe todo en un descriptor no bloqueante (os.write o socket.send). Las escrituras
    parciales y BlockingIOError se reintentan hasta el plazo; luego TimeoutError."""
    view = memoryview(data)
    deadline = time.monotonic() + timeout
    while view:
        try:
            view = view[write(view):]
        except BlockingIOError:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise TimeoutError("escritura sin progreso") from None
            select.select([], [fileno], [], remaining)


def sendable(data):
    """Como elm327_command_sendable: empieza por un carácter visible y lleva CR."""
    return bool(data) and 0x21 <= data[0] <= 0x7E and b"\r" in data


def open_serial(port, baud):
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    attrs = termios.tcgetattr(fd)
    attrs[0] = 0  # iflag
    attrs[1] = 0  # oflag
    attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL  # cflag
    attrs[3] = 0  # lflag
    attrs[4] = attrs[5] = BAUD[baud]
    attrs[6][termios.VMIN] = 0
    attrs[6][termios.VTIME] = 0
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    termios.tcflush(fd, termios.TCIOFLUSH)
    return fd


def reset_board(fd):
    """Reinicio en modo normal (NodeMCU / D1 mini / DevKit: RTS → EN, DTR → GPIO0).

    Al abrir el puerto, Linux activa DTR y RTS; según el orden, la placa puede quedar en
    modo de programación y no arrancar el sketch. Aquí: GPIO0 alto, pulso en EN.
    """
    def bits(request, mask):
        fcntl.ioctl(fd, request, struct.pack("I", mask))

    bits(termios.TIOCMBIC, termios.TIOCM_DTR)
    bits(termios.TIOCMBIS, termios.TIOCM_RTS)
    time.sleep(0.1)
    bits(termios.TIOCMBIC, termios.TIOCM_RTS)
    time.sleep(0.05)
    termios.tcflush(fd, termios.TCIFLUSH)


def printable(data):
    """Bytes del adaptador en texto seguro para la terminal y el registro."""
    return "".join(chr(b) if 0x20 <= b <= 0x7E else f"\\x{b:02X}" for b in data)


def safe_text(text):
    """Escapa los caracteres de control (secuencias de terminal, saltos de línea)."""
    return "".join(c if c.isprintable() else f"\\x{ord(c):02X}" for c in text)


def open_private(path):
    """Abre para añadir, solo legible por el usuario: los registros contienen el VIN."""
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_APPEND, 0o600)
    os.fchmod(fd, 0o600)
    return os.fdopen(fd, "a", encoding="utf-8")


class RfcommAdapter:
    """ELM327 real por RFCOMM."""

    def __init__(self, mac, channel):
        self.mac = mac
        self.channel = channel
        self.sock = None

    def connect(self):
        if self.sock:
            return True
        sock = socket.socket(socket.AF_BLUETOOTH, socket.SOCK_STREAM, socket.BTPROTO_RFCOMM)
        sock.settimeout(15)
        try:
            sock.connect((self.mac, self.channel))
        except OSError as error:
            log(f"Sin conexión Bluetooth con el adaptador: {error}")
            sock.close()
            return False
        sock.setblocking(False)
        self.sock = sock
        log("Conectado por Bluetooth.")
        return True

    def close(self):
        if self.sock:
            self.sock.close()
            self.sock = None

    def fileno(self):
        return self.sock.fileno() if self.sock else None

    def send(self, data):
        try:
            write_all(self.sock.send, self.sock.fileno(), data)
            return True
        except (OSError, TimeoutError) as error:
            log(f"Enlace caído al enviar: {error}")
            self.close()
            return False

    def receive(self):
        """Bytes recibidos; None si el enlace se cayó."""
        try:
            data = self.sock.recv(1024)
        except BlockingIOError:
            return b""
        except OSError as error:
            log(f"Enlace caído: {error}")
            self.close()
            return None
        if not data:
            log("El adaptador cerró la conexión.")
            self.close()
            return None
        return data

    def poll(self, now):
        return b""


def kwp_frame(payload):
    """Línea del ELM327 con cabeceras (ATH1): formato y longitud, destino, ECU 11 y suma."""
    data = bytes.fromhex(payload)
    frame = bytes([0x80 | len(data), 0xF1, 0x11]) + data
    return (frame + bytes([sum(frame) & 0xFF])).hex().upper()


class FakeAdapter:
    """ELM327 simulado (KWP rápido, como el V-LINK con el Aveo)."""

    def __init__(self, off_after, on_after, latency, running_v=13.8, unplug=None):
        self.start = time.monotonic()
        self.off_after = off_after
        self.on_after = on_after
        self.latency = latency
        self.running_v = running_v
        self.unplug = unplug  # (inicio, duración) en s: adaptador desconectado
        self.connected = False
        self.pending = b""
        self.outbox = []  # (hora, bytes)
        self.bus_requests = 0

    def ecu_on(self, now):
        t = now - self.start
        off = self.off_after is not None and t >= self.off_after
        back = self.on_after is not None and t >= self.on_after
        return not off or back

    def unplugged(self, now):
        if not self.unplug:
            return False
        t = now - self.start
        return self.unplug[0] <= t < self.unplug[0] + self.unplug[1]

    def connect(self):
        if self.unplugged(time.monotonic()):
            log("Adaptador simulado desconectado.")
            return False
        self.connected = True
        log("Adaptador simulado conectado.")
        return True

    def close(self):
        self.connected = False

    def fileno(self):
        return None

    def answer(self, cmd, now):
        on = self.ecu_on(now)
        if cmd == "ATZ":
            return "\r\rELM327 v1.5"
        if cmd == "ATI":
            return "ELM327 v1.5"
        if cmd == "ATRV":
            return f"{self.running_v:.1f}V" if on else "11.6V"
        if cmd == "ATDPN":
            return "A5"
        if cmd.startswith("AT"):
            return "OK"
        self.bus_requests += 1
        if not on:
            return "NO DATA"
        t = now - self.start
        rpm = 800 + int(200 * (t % 10) / 10)
        values = {
            "0100": "4100BE3EB811",  # máscaras del Aveo
            "0120": "4120C0000000",
            "010C": f"410C{rpm * 4:04X}",
            "010D": "410D00",
            "0105": f"4105{90 + 40:02X}",
            # Lo demás del catálogo, capturado en el Aveo en ralentí.
            "0101": "41010007E100",
            "0104": "41040B",
            "0106": "410680",
            "0107": "410777",
            "010B": "410B1C",
            "010E": "410E85",
            "010F": "410F5F",
            "0111": "411100",
            "03": "43000000000000",
            "07": "47000000000000",
            "0A": "4A000000000000",
        }
        if cmd == "0902":
            frames = [f"490201000000{ord(FAKE_VIN[0]):02X}"]
            for frame in range(2, 6):
                chunk = FAKE_VIN[1 + (frame - 2) * 4: 1 + (frame - 1) * 4]
                frames.append(f"4902{frame:02X}" + chunk.encode().hex().upper())
            return "\r".join(kwp_frame(frame) for frame in frames)
        return kwp_frame(values[cmd]) if cmd in values else "NO DATA"

    def send(self, data):
        now = time.monotonic()
        if self.unplugged(now):
            self.close()
            return False
        self.pending += data
        while b"\r" in self.pending:
            raw, self.pending = self.pending.split(b"\r", 1)
            cmd = raw.decode("ascii", "replace").strip().upper()
            reply = (self.answer(cmd, now) + "\r\r>").encode()
            self.outbox.append((now + self.latency, reply))
        return True

    def receive(self):
        return b""

    def poll(self, now):
        """Bytes listos; None si el adaptador se acaba de desconectar."""
        if self.connected and self.unplugged(now):
            log("Adaptador simulado desconectado.")
            self.close()
            self.outbox.clear()
            return None
        ready = b""
        while self.outbox and self.outbox[0][0] <= now:
            ready += self.outbox.pop(0)[1]
        return ready


LOG_FILE = None


def log(text):
    stamp = time.strftime("%H:%M:%S")
    line = f"[{stamp}] {safe_text(text)}"
    print(line, file=sys.stderr, flush=True)
    if LOG_FILE:
        LOG_FILE.write(line + "\n")
        LOG_FILE.flush()


def main():
    global LOG_FILE
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--mac", help="MAC del adaptador ELM327")
    source.add_argument("--fake", action="store_true", help="ELM327 simulado")
    parser.add_argument("--channel", type=int, default=1)
    parser.add_argument("--port", default="/dev/ttyUSB0")
    parser.add_argument("--baud", type=int, default=115200, choices=sorted(BAUD))
    parser.add_argument("--out", default="build/host/bridge.jsonl", help="telemetría (JSONL)")
    parser.add_argument("--log", default="build/host/bridge.log", help="registro")
    parser.add_argument("--verbose", action="store_true", help="muestra cada TX/RX")
    parser.add_argument("--fake-off-after", type=float, help="s: llave quitada")
    parser.add_argument("--fake-on-after", type=float, help="s: motor arrancado de nuevo")
    parser.add_argument("--fake-latency", type=float, default=0.05)
    parser.add_argument("--fake-running-v", type=float, default=13.8,
                        help="ATRV con el motor en marcha (Aveo: 12.5)")
    parser.add_argument("--fake-unplug", type=float, nargs=2, metavar=("INICIO", "DURACION"),
                        help="s: adaptador desconectado en esa ventana")
    parser.add_argument("--no-reset", action="store_true", help="no reinicia la placa")
    parser.add_argument("--duration", type=float, help="s: termina solo")
    args = parser.parse_args()

    for path in (args.out, args.log):
        os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
    LOG_FILE = open_private(args.log)
    out = open_private(args.out)

    if args.fake:
        adapter = FakeAdapter(args.fake_off_after, args.fake_on_after, args.fake_latency,
                              args.fake_running_v, args.fake_unplug)
    else:
        adapter = RfcommAdapter(args.mac, args.channel)

    # La placa arranca de cero en cada sesión del puente.
    serial = open_serial(args.port, args.baud)
    if not args.no_reset:
        reset_board(serial)
    log(f"Puente {args.port} <-> {'simulado' if args.fake else args.mac}")
    buffer = b""
    samples = 0
    start = time.monotonic()

    def to_board(text):
        write_all(lambda chunk: os.write(serial, chunk), serial, text.encode() + b"\n")

    def forward(data):
        if args.verbose:
            log(f"RX {printable(data)}")
        for i in range(0, len(data), 64):
            to_board("R " + data[i:i + 64].hex().upper())

    try:
        while args.duration is None or time.monotonic() - start < args.duration:
            fds = [serial] + ([adapter.fileno()] if adapter.fileno() is not None else [])
            readable, _, _ = select.select(fds, [], [], 0.01)
            now = time.monotonic()

            if adapter.fileno() is not None and adapter.fileno() in readable:
                data = adapter.receive()
                if data is None:
                    to_board("D")
                elif data:
                    forward(data)
            ready = adapter.poll(now)
            if ready is None:
                to_board("D")
            elif ready:
                forward(ready)

            if serial not in readable:
                continue
            try:
                chunk = os.read(serial, 4096)
            except BlockingIOError:
                continue
            buffer += chunk
            if len(buffer) > 64 * 1024 and b"\n" not in buffer:
                buffer = b""  # ruido sin fin de línea: se descarta
            while b"\n" in buffer:
                raw, buffer = buffer.split(b"\n", 1)
                text = raw.decode("utf-8", "replace").rstrip("\r")
                if text == "C":
                    to_board("U" if adapter.connect() else "D")
                elif text.startswith("W "):
                    try:
                        data = bytes.fromhex(text[2:])
                    except ValueError:
                        log(f"Línea W inválida: {text!r}")
                        continue
                    # Defensa: un comando vacío, un CR suelto o solo espacios repite el anterior.
                    if not sendable(data):
                        log(f"Rechazado (comando vacío): {printable(data)}")
                        continue
                    if args.verbose:
                        log(f"TX {printable(data)}")
                    if not adapter.send(data):
                        to_board("D")
                elif text.startswith("L "):
                    log(f"placa: {text[2:]}")
                elif text.startswith("J "):
                    sample = safe_text(text[2:])
                    out.write(sample + "\n")
                    out.flush()
                    samples += 1
                    print(sample, flush=True)
                elif text.strip() and text.isprintable():
                    log(f"placa (sin formato): {text}")
                # Lo demás es el arranque de la ROM (74880 baudios): se ignora.
    except KeyboardInterrupt:
        pass
    finally:
        adapter.close()
        os.close(serial)
        extra = f", solicitudes al bus: {adapter.bus_requests}" if args.fake else ""
        log(f"Fin: {samples} muestras{extra}.")
        out.close()
        LOG_FILE.close()


if __name__ == "__main__":
    main()
