import csv
from io import StringIO
from pathlib import Path
import re
import runpy
import subprocess
import tempfile
import unittest
from unittest import mock
from zipfile import ZipFile

import lora_protocol as wire
import pager_settings
from tools import analyze_bench_log, detect_esp32, package_bench, pager_test_payload


ROOT = Path(__file__).resolve().parents[1]
FIXTURES = ROOT / "tests/fixtures"


class FlashProfilesTest(unittest.TestCase):
    def test_partitions_are_aligned_disjoint_and_fit(self):
        contents = {}
        for size, slot in [(8, 0x330000), (16, 0x640000)]:
            with self.subTest(size=size):
                raw = (ROOT / f"esp32/partitions_{size}mb.csv").read_text()
                rows = csv.reader(StringIO("\n".join(line for line in raw.splitlines() if not line.startswith("#"))))
                limit = size * 1024**2
                end = 0x9000  # Bootloader/tabela reservados
                entries = {}
                for row in rows:
                    name, kind, subtype, offset, length, _ = map(str.strip, row)
                    start, length = int(offset, 16), int(length, 16)
                    self.assertGreaterEqual(start, end)
                    self.assertEqual(start % (0x10000 if kind == "app" else 0x1000), 0)
                    self.assertEqual(length % 0x1000, 0)
                    end = start + length
                    self.assertLessEqual(end, limit)
                    entries[name] = (kind, subtype, start, length)
                self.assertEqual(end, limit)
                self.assertEqual(entries["app0"][3], slot)
                self.assertEqual(entries["app1"][3], slot)
                self.assertLess(1_229_943, slot * .8)  # tamanho da baseline
                contents[size] = entries
        for name in ("nvs", "otadata", "app0"):
            self.assertEqual(contents[8][name][:3], contents[16][name][:3])
        self.assertEqual(contents[16]["app1"], ("app", "ota_1", 0x650000, 0x640000))
        self.assertEqual(contents[16]["spiffs"][2:], (0xC90000, 0x360000))
        self.assertEqual(contents[16]["coredump"][2:], (0xFF0000, 0x10000))

    def test_esptool_output_and_profile_mismatch(self):
        log = "esptool v5.0.2\nChip type: ESP32-S3 (QFN56) (revision v0.2)\nDetected flash size: 8MB\n"
        self.assertEqual(detect_esp32.parse_flash_id(log), ("ESP32-S3", 8))
        self.assertEqual(detect_esp32.parse_flash_id(log.replace("8MB", "16 MB")), ("ESP32-S3", 16))
        with self.assertRaisesRegex(ValueError, "esp32s3_8mb"):
            detect_esp32.ensure_profile(8, 16)
        with self.assertRaises(ValueError):
            detect_esp32.ensure_profile(32, 32)
        for invalid in (log.replace("ESP32-S3", "ESP32-C3"), log.replace("8MB", "unknown")):
            with self.assertRaises(ValueError):
                detect_esp32.parse_flash_id(invalid)
        with mock.patch.object(detect_esp32.subprocess, "run", return_value=mock.Mock(returncode=0, stdout=log)) as run:
            self.assertEqual(detect_esp32.detect("COM5", ["esptool"], "usb-reset")[1], 8)
            self.assertEqual(run.call_args.args[0][-2:], ["--no-stub", "flash-id"])
            with self.assertRaises(ValueError):
                detect_esp32.detect("host.local", ["esptool"])
            self.assertEqual(run.call_count, 1)

    def test_guard_hook_fails_closed_before_upload(self):
        env = mock.Mock()
        env.subst.side_effect = lambda key: str(ROOT / "esp32") if key == "$PROJECT_DIR" else "COM3"
        env.PioPlatform().get_package_dir.return_value = "/tmp/core/packages/tool-esptoolpy"
        env.BoardConfig().get.side_effect = lambda name, fallback=None: "16MB" if name.endswith("size") else "usb_reset"
        script = runpy.run_path(str(ROOT / "esp32/guard_upload.py"), init_globals={"Import": lambda name: None, "env": env})
        actions = {call.args[0] for call in env.AddPreAction.call_args_list}
        self.assertEqual(actions, {"upload", "uploadfs", "uploadfsota", "erase_upload"})
        guard = script["guard"]
        with mock.patch.dict(guard.__globals__, {"tool_command": lambda core: ["esptool"],
                                               "detect": lambda *args: ("ESP32-S3", 8)}):
            with mock.patch("sys.stderr", new_callable=StringIO):
                self.assertEqual(guard(None, None, env), 1)
        with mock.patch.dict(guard.__globals__, {"tool_command": lambda core: ["esptool"],
                                               "detect": lambda *args: ("ESP32-S3", 16)}):
            with mock.patch("sys.stdout", new_callable=StringIO):
                self.assertEqual(guard(None, None, env), 0)
                self.assertEqual(script["stop_erase_and_upload"](None, None, env), 1)


class BenchToolTest(unittest.TestCase):
    def test_payload_tool_uses_current_and_explicitly_distinguishes_previous(self):
        vectors = dict(re.findall(r'PAGER_VECTOR\((\w+),\s*"([A-F0-9]+)"\)', (FIXTURES / "pager_vectors.inc").read_text()))
        current = pager_test_payload.make_frame("served", 3, groups=8, timestamp=1760000002, age=20, nonce=123)
        self.assertEqual(current.split(":")[1], vectors["CALL"])
        previous = bytes.fromhex(vectors["CALL_PREVIOUS"])
        current = bytes.fromhex(current.split(":")[1])
        self.assertEqual(len(current), len(previous))
        self.assertEqual(wire.crc8(previous[:-1]), previous[-1])
        self.assertEqual(wire.crc8(current[:-1]), current[-1])
        self.assertEqual(previous[21], 0xFF)
        self.assertEqual(current[21] & 0xFC, 0x80)

    def test_payload_tool_faults_and_states(self):
        now = 1760000000
        for state in pager_test_payload.STATES:
            with self.subTest(state=state):
                frame = pager_test_payload.make_frame(state, 3, timestamp=now, timeout=300)
                _, data, port, _, _ = frame.split(":")
                payload = bytes.fromhex(data)
                self.assertEqual(len(payload), 33)
                self.assertEqual(port, "10")
                self.assertEqual(wire.crc8(payload[:-1]) == payload[-1], state != "invalid")
                epoch = int.from_bytes(payload[22:26], "big")
                if state == "stale":
                    self.assertEqual(epoch, now - 3600)
                if state == "expired":
                    self.assertEqual(epoch, now - 301)
                if state == "unavailable":
                    self.assertEqual(payload[0], 0x24)

    def test_log_analyzer_tracks_boots_and_uses_thresholds(self):
        with (FIXTURES / "bench_serial_synthetic.txt").open() as fixture:
            report = analyze_bench_log.analyze(fixture, min_block=12000)
        self.assertEqual(report["boots_observados"], 2)
        self.assertEqual(report["causas_reset_reportadas"], {"power-on": 1, "task watchdog": 1})
        self.assertEqual(report["metricas"]["interno_livre"]["menor"], 61000)
        self.assertEqual(report["metricas"]["stack_loop"]["resultado"], "REPROVADO")
        self.assertEqual(report["metricas"]["stack_tela"]["resultado"], "APROVADO")
        self.assertEqual(report["contadores_maximos_somados_por_boot"]["rx_ok"], 10)
        self.assertEqual(report["eventos_observados"], {"snapshots_de_chamada": 1, "falhas_comunicacao": 1})
        self.assertEqual(report["resultado"], "REPROVADO")
        self.assertTrue(report["possiveis_tendencias"])
        empty = analyze_bench_log.analyze(["texto sem dados"])
        self.assertEqual(empty["resultado"], "EVIDÊNCIA INSUFICIENTE")
        self.assertEqual(empty["metricas"]["psram_livre"]["resultado"], "MÉTRICA NÃO COLETADA")

    def test_zip_uses_commit_and_artifact_exclusions(self):
        for name in (".env", "esp32/.pio/firmware.elf", "instance/pager.db", "logs/output.log", "orig.zip"):
            self.assertTrue(package_bench.forbidden(name))
        for name in (".env.example", "esp32/include/wifi_secrets.example.h", "PROTOCOL.md"):
            self.assertFalse(package_bench.forbidden(name))
        with tempfile.TemporaryDirectory() as directory:
            repo = Path(directory) / "repo"
            repo.mkdir()
            for operation in (["init", "-q"], ["add", ".env.example"],
                              ["-c", "user.name=Fixture", "-c", "user.email=fixture@example.test",
                               "-c", "commit.gpgsign=false", "-c", "core.hooksPath=/dev/null",
                               "commit", "-qm", "Fixture ZIP"]):
                if operation[0] == "add":
                    (repo / ".env.example").write_text("DB_PASSWORD=\n")
                    (repo / ".env").write_text("untracked fixture only\n")
                subprocess.run(["git", *operation], cwd=repo, check=True)
            commit = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=repo, text=True).strip()
            out = Path(directory) / "package.zip"
            with mock.patch.object(package_bench, "ROOT", repo):
                package_bench.package("HEAD", out)
            with ZipFile(out) as archive:
                self.assertIsNone(archive.testzip())
                folder = f"IoT-Pager-{commit[:7]}"
                self.assertEqual(archive.read(f"{folder}/BENCH_COMMIT.txt").decode().strip(), commit)
                self.assertIn(f"{folder}/.env.example", archive.namelist())
                self.assertNotIn(f"{folder}/.env", archive.namelist())
                self.assertTrue(all("/.git/" not in name for name in archive.namelist()))

    def test_radio_matrix_gate(self):
        common = {"PAGER_TTN_CLASS": "C", "PAGER_TTN_RX2_DR": "DR8",
                  "PAGER_TTN_MAX_UP_BYTES": "14", "PAGER_TTN_MAX_DOWN_BYTES": "33"}
        cases = [
            ("US915", "DR0", "DR8", None, False),
            ("US915", "DR1", "DR8", None, True),
            ("US915", "DR1", "DR7", None, False),
            ("AU915", "DR2", "DR8", None, False),
            ("AU915", "DR2", "DR8", "1", False),
            ("AU915", "DR2", "DR8", "0", True),
            ("AU915", "DR3", "DR8", "1", True),
            ("EU868", "DR0", "DR0", None, True),
            ("EU868", "DR7", "DR0", None, False),
            ("AS923", "DR3", "DR3", "1", False),
        ]
        for region, rate, rx2, dwell, expected in cases:
            with self.subTest(region=region, rate=rate, dwell=dwell):
                env = common | {"PAGER_TTN_REGION": region, "PAGER_TTN_UP_DR": rate, "PAGER_TTN_RX2_DR": rx2}
                if dwell is not None:
                    env["PAGER_TTN_UP_DWELL_TIME"] = dwell
                with mock.patch.dict("os.environ", env, clear=True):
                    if expected:
                        pager_settings.validate_radio_profile()
                    else:
                        with self.assertRaises(ValueError):
                            pager_settings.validate_radio_profile()
