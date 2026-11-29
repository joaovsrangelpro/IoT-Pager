#!/usr/bin/env python3
"""Gera o ZIP de código a partir de um commit, sem incluir o workspace local."""
import argparse
from pathlib import Path, PurePosixPath
import subprocess
import tempfile
from zipfile import ZipFile


ROOT = Path(__file__).resolve().parents[1]


def git(*args):
    return subprocess.check_output(["git", "-C", str(ROOT), *args])


def forbidden(name):
    path = PurePosixPath(name)
    directories = {".git", ".pio", ".platformio", ".venv", ".venv-esp32", "__pycache__", "instance"}
    permitted_sample = {".env.example", "wifi_secrets.example.h"}
    return (bool(directories.intersection(path.parts))
            or path.suffix.lower() in {".zip", ".bin", ".elf", ".log", ".sqlite", ".sqlite3", ".db"}
            or path.name.startswith((".env", "wifi_secrets")) and path.name not in permitted_sample)


def package(revision, output=None):
    commit = git("rev-parse", "--verify", "--end-of-options", revision + "^{commit}").decode().strip()
    files = git("ls-tree", "-r", "--name-only", "-z", commit).decode().strip("\0").split("\0")
    rejected = [name for name in files if forbidden(name)]
    if rejected:
        raise ValueError(f"Arquivos sensíveis ou gerados no commit: {', '.join(rejected)}")
    folder = f"IoT-Pager-{commit[:7]}"
    output = output or ROOT / f"{folder}-bench.zip"
    with tempfile.TemporaryFile() as stream:
        subprocess.run(["git", "-C", str(ROOT), "archive", "--format=zip",
                        f"--prefix={folder}/", commit], stdout=stream, check=True)
        stream.seek(0)
        with ZipFile(stream, "a") as archive:
            archive.writestr(f"{folder}/BENCH_COMMIT.txt", commit + "\n")
            if archive.testzip():
                raise ValueError("Falha de integridade no arquivo ZIP.")
        stream.seek(0)
        with output.open("xb") as destination:
            while chunk := stream.read(65536):
                destination.write(chunk)
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--revision", default="HEAD")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    try:
        print(package(args.revision, args.output))
    except (ValueError, OSError, subprocess.CalledProcessError) as exc:
        parser.exit(2, f"{exc}\n")


if __name__ == "__main__":
    main()
