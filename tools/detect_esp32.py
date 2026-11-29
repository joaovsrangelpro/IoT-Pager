#!/usr/bin/env python3
"""Identifica Flash pelo ROM bootloader. Nenhum comando de escrita é executado."""
import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys


ROOT = Path(__file__).resolve().parents[1]
PORT = re.compile(r"(?:/dev/[^\s]+|COM[1-9][0-9]*)", re.IGNORECASE)
PROFILES = {8: "esp32s3_8mb", 16: "esp32s3_16mb"}


def parse_flash_id(output):
    chip = re.search(r"(?im)^Chip (?:type|is)\s*:?\s*(ESP32-S3(?:[\w-]+)?)(?:\s|$)", output)
    size = re.search(r"(?im)^Detected flash size:\s*(\d+)\s*MB\s*$", output)
    if not chip or not size:
        raise ValueError("A saída do esptool não confirmou um ESP32-S3 e a capacidade física.")
    return chip[1], int(size[1])


def ensure_profile(size, expected):
    if size != expected or size not in PROFILES:
        suggestion = PROFILES.get(size, "nenhum perfil disponível")
        raise ValueError(f"Flash detectada de {size} MiB, perfil exige {expected} MiB. Escolha: {suggestion}.")


def validate_port(port):
    if not PORT.fullmatch(port):
        raise ValueError("Informe uma porta serial local /dev/... ou COMn.")
    return port


def tool_command(core):
    system_python = "Scripts/python.exe" if os.name == "nt" else "bin/python"
    python = core / "penv" / system_python
    package = core / "packages/tool-esptoolpy"
    entry = package / "esptool.py"
    if not python.is_file() or not entry.is_file():
        raise ValueError("esptool local não encontrado. Confira esp32/.platformio ou informe --core-dir.")
    return [str(python), str(entry)]


def detect(port, command, reset="default-reset"):
    validate_port(port)
    try:
        completed = subprocess.run(
            [*command, "--chip", "esp32s3", "--port", port, "--baud", "115200",
             "--before", reset, "--after", "hard-reset", "--no-stub", "flash-id"],
            capture_output=True, text=True, timeout=25,
        )
    except subprocess.TimeoutExpired as exc:
        raise ValueError("Espere o upload/monitor parar e tente novamente. A detecção excedeu 25 s.") from exc
    if completed.returncode:
        diagnostics = (completed.stdout + "\n" + completed.stderr).strip()
        if diagnostics:
            print(diagnostics, file=sys.stderr)
        raise ValueError("esptool não identificou a Flash. Confira porta, cabo, BOOT e tipo de reset.")
    return parse_flash_id(completed.stdout)


def select_port(port, command):
    if port:
        return validate_port(port)
    probe = 'from serial.tools.list_ports import comports; print("\\n".join(p.device for p in comports() if p.vid))'
    found = subprocess.run([command[0], "-c", probe], capture_output=True, text=True, timeout=8, check=True)
    ports = [line for line in found.stdout.splitlines() if PORT.fullmatch(line)]
    # No macOS, /dev/tty.* e /dev/cu.* identificam a mesma porta, prefira cu.
    ports = [p for p in ports if not p.startswith("/dev/tty.") or "/dev/cu." + p[9:] not in ports]
    if len(ports) != 1:
        available = ", ".join(ports) if ports else "nenhuma USB"
        raise ValueError(f"Portas candidatas: {available}. Confira pio device list e passe --port.")
    return ports[0]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", help="porta serial local, e.g. /dev/cu.usbmodem... ou COM5")
    parser.add_argument("--core-dir", type=Path, default=Path(os.environ.get("PLATFORMIO_CORE_DIR", ROOT / "esp32/.platformio")))
    parser.add_argument("--reset", choices=("default-reset", "usb-reset", "no-reset"), default="default-reset")
    parser.add_argument("--expect", type=int, choices=PROFILES, help="exija capacidade específica")
    args = parser.parse_args()
    try:
        command = tool_command(args.core_dir)
        port = select_port(args.port, command)
        chip, size = detect(port, command, args.reset)
        print(f"Porta {port} | Chip {chip} | Flash física {size} MiB")
        ensure_profile(size, args.expect if args.expect is not None else size)
    except (ValueError, OSError, subprocess.SubprocessError) as exc:
        parser.exit(2, f"{exc}\n")
    environment = PROFILES[size]
    pio = ".venv-esp32/bin/pio" if os.name != "nt" else r".venv-esp32\Scripts\pio.exe"
    quoted_port = shlex.quote(port) if os.name != "nt" else subprocess.list2cmdline([port])
    print(f"Perfil {environment}\nCompilar: {pio} run -d esp32 -e {environment}")
    print(f"Gravar quando autorizado: {pio} run -d esp32 -e {environment} -t upload --upload-port {quoted_port}")


if __name__ == "__main__":
    main()
