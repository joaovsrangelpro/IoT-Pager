import base64
import concurrent.futures
import json
import os
import re
import struct
import unittest
from datetime import datetime, timedelta, timezone
from pathlib import Path
from unittest import mock

import psycopg
from psycopg.conninfo import conninfo_to_dict

import app
import lora_protocol as wire
import queue_radio
import pager_settings


ROOT = Path(__file__).resolve().parents[1]
VECTORS = dict(re.findall(r'PAGER_VECTOR\((\w+),\s*"([A-F0-9]+)"\)',
                          (ROOT / "tests/fixtures/pager_vectors.inc").read_text()))
AUTH = {"Authorization": "Bearer test-gateway-token"}
STATION = 4294967299


class VersionTwoTest(unittest.TestCase):
    def test_shared_vectors(self):
        inputs = {
            "WAIT_LARGE": (STATION, 2**63 - 1, "waiting", 2, 7, 9, 1760000000, 0, 123),
            "CALL": (3, 42, "served", 0, 8, None, 1760000002, 20, 123),
            "FREE": (3, 0, "available", 0, 0, None, 1760000000, 0, 123),
            "CANCEL": (3, 42, "cancelled", 0, 5, None, 1760000004, 0, 123),
        }
        for name, args in inputs.items():
            with self.subTest(name=name):
                self.assertEqual(wire.encode_snapshot(*args).hex().upper(), VECTORS[name])
        long_call = wire.encode_snapshot(3, 42, "served", 0, 8, None, 1760000002, 20, 123, call_timeout=300)
        self.assertEqual(long_call.hex().upper(), VECTORS["CALL_LONG"])
        conflict = wire.encode_snapshot(3, 0, "unavailable", 0, 8, None, 1760000003, 0, 123)
        self.assertEqual(conflict.hex().upper(), VECTORS["CONFLICT"])
        self.assertEqual(wire.decode_presence(bytes.fromhex(VECTORS["PRESENCE"]), 10),
                         {"establishment_id": str(STATION), "nonce": 123, "reason": "boot"})

    def test_bad_presence_and_snapshot_constraints(self):
        raw = bytes.fromhex(VECTORS["PRESENCE"])
        for changed, port in [(raw, 5), (raw[:-1], 10), (raw[:-1] + b"\0", 10)]:
            self.assertIsNone(wire.decode_presence(changed, port))
        for kind, station, nonce in [(0x92, 3, 1), (0x82, 2**63, 1), (0x82, 3, 0)]:
            body = struct.pack(">BQI", kind, station, nonce)
            self.assertIsNone(wire.decode_presence(body + bytes([wire.crc8(body)]), 10))
        for change in [
            {"entry_id": 2**63}, {"entry_id": 0}, {"groups": 65536},
            {"position": 9}, {"served_age": 1}, {"server_epoch": 0}, {"wait_minutes": 255},
            {"establishment_id": -1}, {"status": "other"}, {"nonce": 0},
        ]:
            values = dict(establishment_id=3, entry_id=42, status="waiting", position=2,
                          groups=7, wait_minutes=9, server_epoch=1760000000, served_age=0, nonce=123)
            with self.subTest(change=change), self.assertRaises(ValueError):
                wire.encode_snapshot(**(values | change))

    def test_gateway_auth_presence_and_bad_requests(self):
        client = app.app.test_client()
        data = {"device_id": "pager-a", "f_port": 10,
                "frm_payload": base64.b64encode(bytes.fromhex(VECTORS["PRESENCE"])).decode()}
        with mock.patch.dict(os.environ, {"PAGER_GATEWAY_TOKEN": "test-gateway-token"}):
            self.assertEqual(client.post("/lora/presence", json=data).status_code, 401)
            ok = client.post("/lora/presence", json=data, headers=AUTH)
            self.assertEqual(ok.json["device_id"], "pager-a")
            self.assertEqual(ok.json["establishment_id"], str(STATION))
            for change in [{"device_id": "a/#"}, {"device_id": "PAGER-A"},
                           {"f_port": 5}, {"frm_payload": "invalid"}]:
                self.assertEqual(client.post("/lora/presence", json=data | change,
                                             headers=AUTH).status_code, 400)
            bad = {"device_id": "pager-a", "establishment_id": "3", "nonce": 1}
            self.assertEqual(client.post("/lora/snapshot", json=[bad, bad], headers=AUTH).status_code, 400)
            self.assertEqual(client.get("/establishments/3/lora/downlinks?version=9").status_code, 400)
            with mock.patch.object(app.db, "connect_db", side_effect=psycopg.OperationalError):
                self.assertEqual(client.post("/lora/snapshot", json=[bad], headers=AUTH).status_code, 503)

    def test_call_expiry_has_no_database_side_effects(self):
        now = 1760000000
        for timeout in (120, 300):
            for offset, expected in [(timeout - 1, "served"), (timeout, "available"), (None, "available")]:
                with self.subTest(timeout=timeout, offset=offset):
                    called = None if offset is None else now - offset
                    row = ("pager-a", STATION, 123, 42, "served", called, 0, 4, 12, None, now)
                    snapshot = queue_radio.downlink(row, timeout=timeout)
                    self.assertEqual(snapshot["status"], expected)
                    self.assertEqual(snapshot["entry_id"], "42")
                    self.assertEqual(snapshot["people"], 12)
                    if called is None:
                        self.assertEqual(snapshot["issue"], "invalid_served_at")
                    if expected == "served":
                        self.assertEqual(snapshot["expires_epoch"], called + timeout)

    def test_service_configuration_blocks_incomplete_live_publish(self):
        with mock.patch.dict(os.environ, {}, clear=True):
            self.assertEqual(pager_settings.call_timeout(), 120)
            self.assertEqual(pager_settings.downlink_mode(), "dry-run")
        common = {"TTN_APP_ID": "pager-test", "PAGER_TTN_REGION": "US915",
                  "PAGER_TTN_UP_DR": "DR3", "PAGER_TTN_RX2_DR": "DR8",
                  "PAGER_TTN_CLASS": "C", "PAGER_TTN_MAX_UP_BYTES": "14",
                  "PAGER_TTN_MAX_DOWN_BYTES": "33", "PAGER_DOWNLINK_MODE": "replace"}
        with mock.patch.dict(os.environ, common, clear=True):
            with self.assertRaises(ValueError):
                pager_settings.downlink_mode()
        with mock.patch.dict(os.environ, common | {"PAGER_TTN_QUEUE_EXCLUSIVE": "1"}, clear=True):
            self.assertEqual(pager_settings.downlink_mode(), "replace")
        with mock.patch.dict(os.environ, common | {"PAGER_DOWNLINK_MODE": "push", "PAGER_TTN_MAX_UP_BYTES": "11"}, clear=True):
            with self.assertRaises(ValueError):
                pager_settings.downlink_mode()
        with mock.patch.dict(os.environ, {"PAGER_CALL_TIMEOUT_SECONDS": "512"}, clear=True):
            with self.assertRaises(ValueError):
                pager_settings.call_timeout()



TEST_DSN = os.environ.get("PAGER_TEST_POSTGRES_DSN")


@unittest.skipUnless(TEST_DSN, "PAGER_TEST_POSTGRES_DSN ausente (PostgreSQL descartável)")
class LocalPostgresTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        options = conninfo_to_dict(TEST_DSN)
        if (options.get("host") not in {"localhost", "127.0.0.1", "::1"}
                or options.get("hostaddr") or options.get("service")
                or not options.get("dbname", "").startswith("pager_a3_test")):
            raise RuntimeError("Use um banco novo, prefixo pager_a3_test e host no loopback.")
        with psycopg.connect(TEST_DSN) as connection:
            if connection.execute(
                "SELECT count(*) FROM pg_tables WHERE schemaname = 'public'"
            ).fetchone()[0]:
                raise RuntimeError("O banco de testes precisa estar vazio.")
            connection.execute("""
                CREATE TABLE public.clientes (
                    id SERIAL PRIMARY KEY, nome TEXT NOT NULL, cpf TEXT NOT NULL UNIQUE,
                    rfid TEXT UNIQUE, link TEXT, email TEXT, celular TEXT, telefone TEXT
                )
            """)
            connection.execute((ROOT / "schema.sql").read_text())
        cls.addClassCleanup(cls.drop_fixture)

    @classmethod
    def drop_fixture(cls):
        with psycopg.connect(TEST_DSN) as connection:
            connection.execute("""
                DROP TABLE public.iot_pager_queue_entry, public.iot_pager_establishment, public.clientes;
                DROP TYPE public.iot_pager_queue_status;
            """)

    def setUp(self):
        self.connection = psycopg.connect(TEST_DSN, autocommit=True)
        self.addCleanup(self.connection.close)
        self.connection.execute("""
            TRUNCATE public.iot_pager_queue_entry, public.iot_pager_establishment, public.clientes RESTART IDENTITY;
            INSERT INTO public.clientes (id, nome, cpf) VALUES (1, 'A', '1'), (2, 'B', '2'), (3, 'C', '3');
            INSERT INTO public.iot_pager_establishment (id, name) VALUES
                (3, 'Restaurante'), (4294967299, 'Lanchonete');
        """)
        connection_patch = mock.patch.object(app.db, "connect_db", side_effect=lambda: psycopg.connect(TEST_DSN))
        connection_patch.start()
        self.addCleanup(connection_patch.stop)
        env_patch = mock.patch.dict(os.environ, {"PAGER_GATEWAY_TOKEN": "test-gateway-token", "TTN_APP_ID": "pager-tests", "PAGER_DOWNLINK_MODE": "dry-run", "PAGER_CALL_TIMEOUT_SECONDS": "120"})
        env_patch.start()
        self.addCleanup(env_patch.stop)
        self.client = app.app.test_client()
        self.now = datetime.now(timezone.utc).replace(microsecond=0)

    def insert(self, entry, *, station=3, user=1, status="waiting", device=None,
               joined=None, served=None, size=2, reservation=None, telegram=None):
        self.connection.execute("""
            INSERT INTO public.iot_pager_queue_entry
                (id, establishment_id, user_id, status, joined_at, served_at, lora_modem_id,
                 party_size, reservation_code, telegram_chat_id)
            VALUES (%s, %s, %s, %s, %s, %s, %s, %s, %s, %s)
        """, (entry, station, user, status, joined or self.now - timedelta(minutes=15),
              served, device, size, reservation, telegram))

    def snapshots(self, *devices):
        data = [{"device_id": d, "establishment_id": str(est), "nonce": 123}
                for d, est in devices]
        response = self.client.post("/lora/snapshot", json=data, headers=AUTH)
        self.assertEqual(response.status_code, 200)
        self.assertFalse(response.json["errors"])
        return {row["lora_modem_id"]: row for row in response.json["downlinks"]}

    def test_empty_queue_then_advance_and_reuse_across_establishments(self):
        self.assertEqual(self.snapshots(("pager-a", 3))["pager-a"]["status"], "available")
        self.insert(21, device="pager-a", user=2, size=4)
        self.insert(20, device="pager-b", size=2)  # same timestamp, lower ID
        self.insert(22, station=STATION, device="pager-c", user=2, size=3)
        states = self.snapshots(("pager-a", 3), ("pager-b", 3), ("pager-c", STATION))
        self.assertEqual((states["pager-a"]["position"], states["pager-b"]["position"]), (2, 1))
        self.assertEqual((states["pager-a"]["groups"], states["pager-a"]["people"]), (2, 6))
        self.assertEqual(states["pager-c"]["people"], 3)
        self.assertIsNone(states["pager-a"]["wait_minutes"])
        route = "/establishments/3/queue/20/serve"
        self.assertEqual(self.client.post(route).status_code, 302)
        called = self.connection.execute(
            "SELECT served_at FROM public.iot_pager_queue_entry WHERE id=20"
        ).fetchone()[0]
        self.assertIsNotNone(called)
        self.assertEqual(self.client.post(route).status_code, 400)
        states = self.snapshots(("pager-a", 3), ("pager-b", 3))
        self.assertEqual(states["pager-a"]["position"], 1)
        self.assertEqual(states["pager-b"]["status"], "served")
        self.assertEqual(states["pager-b"]["served_epoch"], int(called.timestamp()))
        self.connection.execute("UPDATE public.iot_pager_queue_entry SET served_at=now()-interval '5 minutes 1 second' WHERE id=20")
        self.assertEqual(self.snapshots(("pager-b", 3))["pager-b"]["status"], "available")
        self.assertEqual(self.connection.execute(
            "SELECT status::text FROM public.iot_pager_queue_entry WHERE id=20").fetchone()[0], "served")
        self.insert(2**48, station=STATION, user=3, device=" PAGER-B ", joined=self.now)
        previous = self.snapshots(("pager-b", 3))["pager-b"]
        self.assertEqual((previous["status"], previous["entry_id"]), ("available", "0"))
        present = self.snapshots(("pager-b", STATION))["pager-b"]
        self.assertEqual((present["status"], present["entry_id"]), ("waiting", str(2**48)))
        v2_url = f"/establishments/{STATION}/lora/downlinks?version=2&device_id=pager-b&nonce=123"
        self.assertEqual(self.client.get(v2_url, headers=AUTH).json["downlinks"][0]["entry_id"], str(2**48))

    def test_crud_preserves_reservation_and_telegram_fields(self):
        self.assertIn("entrou na fila", self.client.post("/establishments/3/queue/new",
                      data={"user_id": 1, "party_size": 3, "lora_modem_id": "pager-a"}).text)
        entry = self.connection.execute(
            "UPDATE public.iot_pager_queue_entry SET reservation_code='R-1', telegram_chat_id=-1234 RETURNING id"
        ).fetchone()[0]
        route = f"/establishments/3/queue/{entry}"
        self.assertEqual(self.client.post(route + "/edit", data={"party_size": 5}).status_code, 302)
        self.assertIn("1 grupo(s) · 5 pessoa(s)", self.client.get("/establishments/3/queue").text)
        self.assertEqual(self.client.post(route + "/cancel").status_code, 302)
        state = self.snapshots(("pager-a", 3))["pager-a"]
        self.assertEqual(state["status"], "cancelled")
        self.client.post("/establishments/3/delete")
        self.assertEqual(self.connection.execute("""
            SELECT reservation_code, telegram_chat_id, party_size, status::text, served_at
            FROM public.iot_pager_queue_entry WHERE id=%s
        """, (entry,)).fetchone(), ("R-1", -1234, 5, "cancelled", None))

    def test_flask_serializes_association_across_establishments(self):
        def register(station, user):
            return app.app.test_client().post(f"/establishments/{station}/queue/new",
                data={"user_id": user, "party_size": 1, "lora_modem_id": "pager-lock"}).text
        with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
            a = pool.submit(register, 3, 1)
            b = pool.submit(register, STATION, 2)
            results = (a.result(), b.result())
        self.assertEqual(sum("entrou na fila" in result for result in results), 1)
        self.assertEqual(sum("já está em uso" in result for result in results), 1)

    def test_schema_eta_and_grafana_queries(self):
        columns = self.connection.execute("""
            SELECT column_name, data_type, character_maximum_length
            FROM information_schema.columns
            WHERE table_schema='public' AND table_name='iot_pager_queue_entry'
            ORDER BY ordinal_position
        """).fetchall()
        self.assertEqual([column[0] for column in columns],
                         ["id", "user_id", "establishment_id", "party_size", "status",
                          "joined_at", "lora_modem_id", "served_at", "reservation_code",
                          "telegram_chat_id"])
        self.assertEqual(columns[-2:], [("reservation_code", "character varying", 255),
                                       ("telegram_chat_id", "integer", None)])
        for i in range(4):
            self.insert(70 + i, status="served", served=self.now - timedelta(minutes=8 - 2 * i))
        self.insert(80, device="pager-a", joined=self.now - timedelta(minutes=1), size=5)
        self.insert(81, status="cancelled", size=7)
        self.assertEqual(self.snapshots(("pager-a", 3))["pager-a"]["wait_minutes"], 2)
        seen = json.loads((ROOT / "integrations/grafana/dashboard_pager.json").read_text())
        version2 = json.loads((ROOT / "integrations/grafana/dashboard_pager_v2.json").read_text())
        rows = []
        for p in seen["panels"]:
            query = p["targets"][0]["rawSql"]
            other = version2["spec"]["elements"][f'panel-{p["id"]}']["spec"]["data"]["spec"]["queries"][0]
            self.assertEqual(query, other["spec"]["query"]["spec"]["rawSql"])
            query = (query.replace('${restaurante:sqlstring}', "'3'").replace('${__interval_ms}', "60000")
                     .replace("$__timeFrom()", "(now() - interval '20 minutes')").replace("$__timeTo()", "now()")
                     .replace("$__timeFilter(served_at)", "served_at BETWEEN now() - interval '20 minutes' AND now()")
                     .replace("$__timeFilter(joined_at)", "joined_at BETWEEN now() - interval '20 minutes' AND now()"))
            rows.append(self.connection.execute(query).fetchall())
        self.assertEqual(rows[0][-1][1:], (1, 5))
        self.assertTrue(rows[1])
        self.assertIn(("7", 1), rows[2])

    def test_end_to_end_queue_replay_through_node_red_and_firmware(self):
        import shutil
        import subprocess
        import tempfile

        if not (shutil.which("node") and shutil.which("c++")):
            self.skipTest("Node.js e c++ são necessários para o replay ponta a ponta.")
        epoch = int(self.now.timestamp())
        targets = [("pager-a", 3), ("pager-b", STATION)]
        presences = []
        for device, station in targets:
            body = struct.pack(">BQI", 0x82, station, 123)
            raw = base64.b64encode(body + bytes([wire.crc8(body)])).decode()
            p = self.client.post("/lora/presence", json={"device_id": device, "f_port": 10,
                                 "frm_payload": raw}, headers=AUTH)
            self.assertEqual(p.status_code, 200)
            presences.append(p.json | {"payload": raw})
        steps = []

        def collect(seconds):
            when = self.now + timedelta(seconds=seconds)
            sql = queue_radio.SNAPSHOT_SQL.replace("statement_timestamp()", f"TIMESTAMPTZ '{when.isoformat()}'")
            with mock.patch.object(queue_radio, "SNAPSHOT_SQL", sql):
                snapshots = list(self.snapshots(*targets).values())
            steps.append({"epoch": epoch + seconds, "snapshots": snapshots})

        collect(0)  # A: available, no association
        self.insert(10, user=1)
        self.insert(11, user=2, device="pager-a")
        self.insert(12, user=3, device="pager-b", station=STATION)
        collect(11)  # B and I: independent positions and destinations
        self.assertEqual(self.client.post("/establishments/3/queue/10/serve").status_code, 302)
        collect(22)  # C: pager-a moves to first position
        self.assertEqual(self.client.post("/establishments/3/queue/11/serve").status_code, 302)
        collect(33)  # D: call, with a real served_at set by Flask
        collect(130)  # E: expiration on server
        self.insert(13, user=1, device="pager-a", joined=self.now)
        collect(141)  # G: new order replaces the previous one
        self.assertEqual(self.client.post("/establishments/3/queue/13/cancel").status_code, 302)
        collect(152)  # F: cancellation without alert
        collect(163)  # unchanged: no transmission

        process = subprocess.run(["node", "tests/test_node_red.js", "--replay"], cwd=ROOT,
            input=json.dumps({"app": "pager-tests", "steps": steps, "presences": presences}),
            text=True, capture_output=True, check=True)
        messages = json.loads(process.stdout)
        self.assertEqual([[item["device"] for item in rows] for rows in messages],
                         [["pager-a", "pager-b"], ["pager-a", "pager-b"],
                          ["pager-a"], ["pager-a"], ["pager-a"], ["pager-a"], ["pager-a"], []])
        with tempfile.TemporaryDirectory() as tmp:
            replay = Path(tmp) / "pager-replay"
            subprocess.run(["c++", "-std=c++17", "-I", "esp32/src",
                            "esp32/test/test_pager_protocol.cpp", "esp32/src/pager_protocol.cpp",
                            "esp32/src/pager_session.cpp", "-o", str(replay)], cwd=ROOT, check=True)
            for device, station in targets:
                records = [f"{station} 123"]
                expected = [1, 2, 2, 3, 1, 2, 4] if device == "pager-a" else [1, 2]
                for i, screen in enumerate(expected):
                    step = steps[i]
                    item = next(r for r in messages[i] if r["device"] == device)
                    if i == 4:  # local expiry before any expiry downlink arrives
                        records.append("129000 1 tick")
                    records.append(f'{(step["epoch"] - epoch) * 1000} {screen} {item["hex"]}')
                records.append("165000 5 disconnect")  # H
                subprocess.run([replay, "--replay"], input="\n".join(records) + "\n",
                               text=True, check=True)

    def test_external_writers_and_queue_stress(self):
        self.connection.execute("""
            INSERT INTO public.clientes (id, nome, cpf)
            SELECT n, 'Teste ' || n, 'F' || n FROM generate_series(100,579) n;
            INSERT INTO public.iot_pager_queue_entry (id,user_id,establishment_id,party_size,joined_at)
            SELECT n, n, CASE WHEN n % 2 = 0 THEN 3 ELSE 4294967299 END,
                   (n % 6) + 1, NOW() - INTERVAL '20 minutes'
            FROM generate_series(100,579) n;
        """)
        # A criação, os metadados e a associação abaixo vêm de uma conexão externa.
        self.connection.execute("""
            UPDATE public.iot_pager_queue_entry
            SET lora_modem_id='stress-pager', reservation_code='reserva-ficticia-123',
                telegram_chat_id=-4321
            WHERE id=578
        """)
        state = self.snapshots(("stress-pager", 3))["stress-pager"]
        self.assertEqual((state["position"], state["groups"]), (240, 240))
        self.assertNotIn("reservation_code", state)
        self.assertNotIn("telegram_chat_id", state)
        self.connection.execute("UPDATE public.iot_pager_queue_entry SET party_size=10 WHERE id % 2 = 0")
        state = self.snapshots(("stress-pager", 3))["stress-pager"]
        self.assertEqual(state["people"], 2400)
        self.connection.execute("UPDATE public.iot_pager_queue_entry SET lora_modem_id=' STRESS-PAGER ' WHERE id=579")
        state = self.snapshots(("stress-pager", 3))["stress-pager"]
        self.assertEqual((state["status"], state["issue"], state["entry_id"]),
                         ("unavailable", "conflicting_assignment", "0"))
        self.connection.execute("UPDATE public.iot_pager_queue_entry SET lora_modem_id=NULL WHERE id=579")
        self.connection.execute("""
            UPDATE public.iot_pager_queue_entry SET status='served', served_at=NOW()
            WHERE id % 2 = 0 AND id < 578;
            UPDATE public.iot_pager_queue_entry SET status='cancelled' WHERE id % 2 = 1;
        """)
        state = self.snapshots(("stress-pager", 3))["stress-pager"]
        self.assertEqual((state["position"], state["groups"]), (1, 1))
        self.connection.execute("UPDATE public.iot_pager_queue_entry SET status='served' WHERE id=578")
        state = self.snapshots(("stress-pager", 3))["stress-pager"]
        self.assertEqual((state["status"], state["issue"]), ("available", "invalid_served_at"))
        self.assertEqual(self.connection.execute("""
            SELECT reservation_code, telegram_chat_id, served_at FROM public.iot_pager_queue_entry WHERE id=578
        """).fetchone(), ("reserva-ficticia-123", -4321, None))
