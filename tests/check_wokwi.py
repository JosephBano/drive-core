import json
import sys
import tomllib
from pathlib import Path


def nonempty_file(path):
    if not path.is_file() or path.stat().st_size == 0:
        raise SystemExit(f"Falta un archivo de firmware no vacío: {path}")
    return path


def main(firmware_dir):
    config = tomllib.loads((firmware_dir / "wokwi.toml").read_text())["wokwi"]
    if config["version"] != 1:
        raise SystemExit("Versión de configuración Wokwi incompatible")
    json.loads((firmware_dir / "diagram.json").read_text())

    elf = nonempty_file(firmware_dir / config["elf"])
    with elf.open("rb") as file:
        if file.read(4) != b"\x7fELF":
            raise SystemExit(f"{elf} no es un archivo ELF")

    manifest = nonempty_file(firmware_dir / config["firmware"])
    flash_files = json.loads(manifest.read_text())["flash_files"]
    if not flash_files:
        raise SystemExit(f"{manifest} no contiene imágenes de flash")
    for image in flash_files.values():
        nonempty_file(manifest.parent / image)

    print("Configuración Wokwi y archivos de firmware verificados")


if __name__ == "__main__":
    main(Path(sys.argv[1]))
