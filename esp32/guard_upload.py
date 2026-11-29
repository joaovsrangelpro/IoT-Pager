"""Preflight do upload serial PlatformIO para os perfis físicos."""
from pathlib import Path
import sys

Import("env")
sys.path.insert(0, str(Path(env.subst("$PROJECT_DIR")).parent / "tools"))
from detect_esp32 import detect, ensure_profile, tool_command, validate_port


def guard(source, target, env):
    port = env.subst("$UPLOAD_PORT")
    try:
        validate_port(port)
        core = Path(env.PioPlatform().get_package_dir("tool-esptoolpy")).parents[1]
        board = env.BoardConfig()
        expected = int(board.get("upload.flash_size").replace("MB", ""))
        reset = board.get("upload.before_reset", "default-reset").replace("_", "-")
        chip, size = detect(port, tool_command(core), reset)
        ensure_profile(size, expected)
    except (ValueError, OSError, TypeError) as exc:
        print(f"Gravação interrompida antes de escrever: {exc}", file=sys.stderr)
        return 1
    print(f"Pré-verificação: {chip} em {port}, Flash física {size} MiB.")
    return 0


def stop_erase_and_upload(source, target, env):
    print("O alvo erase_upload é desabilitado para preservar NVS. Use upload com a porta e o perfil verificados.")
    return 1


for action in ("upload", "uploadfs", "uploadfsota"):
    env.AddPreAction(action, guard)
env.AddPreAction("erase_upload", stop_erase_and_upload)
