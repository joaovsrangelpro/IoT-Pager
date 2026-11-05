"""Combina as mesmas imagens e offsets utilizados pelo upload do PlatformIO.

Referência: https://docs.wokwi.com/vscode/platformio
"""

from pathlib import Path
import shlex
import subprocess

Import("env")


def merge_firmware(source, target, env):
    board = env.BoardConfig()
    build_dir = Path(env.subst("$BUILD_DIR"))
    images = list(env.get("FLASH_EXTRA_IMAGES", []))
    images.append((env.subst("$ESP32_APP_OFFSET"), str(target[0])))
    # pioarduino 55.03.30-2 fornece o esptool 5 pelo comando OBJCOPY.
    command = shlex.split(env.subst("$OBJCOPY")) + [
        "--chip", board.get("build.mcu"),
        "merge-bin", "-o", str(build_dir / "firmware.merged.bin"),
        "--flash-mode", env.subst("${__get_board_flash_mode(__env__)}"),
        "--flash-size", board.get("upload.flash_size"),
    ]
    for offset, path in images:
        command.extend([
            hex(offset) if isinstance(offset, int) else str(offset),
            env.subst(str(path)),
        ])
    subprocess.run(command, check=True)


env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", merge_firmware)
