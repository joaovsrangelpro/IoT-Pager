"""Testes do contrato LoRa e da rota de downlinks (sem banco real).

Execute na raiz do projeto: python -m unittest discover -s tests -v
Os vetores são os mesmos de esp32/test/test_pager_protocol.cpp.
"""

import base64
import os
import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import lora_protocol  # noqa: E402

MODEM_ID = "44098"  # formato já usado em iot_pager_queue_entry.lora_modem_id
WAITING_HEX = "01000000030000002A0005007B"
SERVED_HEX = "01000000030000002A0000013D"


class ProtocolTest(unittest.TestCase):
    def test_crc8_check_value(self):
        self.assertEqual(lora_protocol.crc8(b"123456789"), 0xF4)

    def test_golden_vectors_match_firmware(self):
        waiting = lora_protocol.encode_queue_update(3, 42, 5, "waiting")
        served = lora_protocol.encode_queue_update(3, 42, 0, "served")
        self.assertEqual(waiting.hex().upper(), WAITING_HEX)
        self.assertEqual(served.hex().upper(), SERVED_HEX)
        self.assertEqual(len(waiting), 13)

    def test_status_codes_follow_postgres_enum(self):
        self.assertEqual(
            lora_protocol.STATUS_CODES,
            {"waiting": 0, "served": 1, "cancelled": 2},
        )
        with self.assertRaises(ValueError):
            lora_protocol.encode_queue_update(3, 42, 1, "called")

    def test_modem_id_normalization(self):
        self.assertEqual(lora_protocol.normalize_modem_id(" 44098 "), MODEM_ID)
        self.assertEqual(
            lora_protocol.normalize_modem_id("Pager-01"), "pager-01"
        )
        for invalid in ("", "ab", "-4409", "4409-", "44--98", "44 098", "a" * 37):
            with self.assertRaises(ValueError):
                lora_protocol.normalize_modem_id(invalid)

    def test_ranges(self):
        with self.assertRaises(ValueError):
            lora_protocol.encode_queue_update(2**32, 1, 1, "waiting")
        with self.assertRaises(ValueError):
            lora_protocol.encode_queue_update(1, 2**32, 1, "waiting")
        with self.assertRaises(ValueError):
            lora_protocol.encode_queue_update(1, 1, 70000, "waiting")

    def test_hello_from_firmware(self):
        hello = bytes.fromhex("81000000030000002A00B3")
        self.assertEqual(
            lora_protocol.decode_hello(hello),
            {"establishment_id": 3, "last_entry_id": 42, "reason": "boot"},
        )
        self.assertIsNone(lora_protocol.decode_hello(hello[:-1] + b"\x00"))
        self.assertIsNone(lora_protocol.decode_hello(b"\x81"))

    def test_ttn_downlink(self):
        payload = bytes.fromhex(WAITING_HEX)
        with mock.patch.dict(os.environ, {}, clear=False):
            os.environ.pop("TTN_APP_ID", None)
            message = lora_protocol.ttn_downlink(MODEM_ID, payload)
        self.assertEqual(message["topic"], "v3/iot/devices/44098/down/push")
        downlink = message["body"]["downlinks"][0]
        self.assertEqual(downlink["f_port"], 10)
        self.assertEqual(base64.b64decode(downlink["frm_payload"]), payload)


class FakeResult:
    def __init__(self, rows):
        self.rows = rows

    def fetchone(self):
        return self.rows[0] if self.rows else None

    def fetchall(self):
        return self.rows


class FakeConnection:
    """Responde às consultas da rota sem acessar o PostgreSQL."""

    def __init__(self, establishment, rows):
        self.establishment = establishment
        self.rows = rows
        self.queries = []

    def execute(self, query, params=()):
        self.queries.append((query, params))
        if "FROM public.iot_pager_establishment" in query:
            return FakeResult([self.establishment] if self.establishment else [])
        return FakeResult(self.rows)

    def close(self):
        pass


class DownlinkRouteTest(unittest.TestCase):
    def setUp(self):
        import app

        self.app = app
        self.client = app.app.test_client()

    def get(self, connection):
        with mock.patch.object(self.app.db, "connect_db", return_value=connection):
            return self.client.get("/establishments/3/lora/downlinks")

    def test_builds_downlinks_from_queue_state(self):
        connection = FakeConnection(
            (3, "Restaurante"),
            [
                (42, MODEM_ID, "waiting", 5),
                (43, "44100", "served", 0),
                (2**33, "44092", "waiting", 1),
            ],
        )
        response = self.get(connection)
        self.assertEqual(response.status_code, 200)
        data = response.get_json()
        self.assertEqual(data["establishment_id"], 3)
        self.assertEqual(len(data["downlinks"]), 2)
        first = data["downlinks"][0]
        self.assertEqual(first["payload_hex"], WAITING_HEX)
        self.assertEqual(first["position"], 5)
        self.assertEqual(first["topic"], "v3/iot/devices/44098/down/push")
        self.assertEqual(data["downlinks"][1]["status"], "served")
        # ID acima de 32 bits é reportado, não truncado.
        self.assertEqual(data["errors"][0]["entry_id"], 2**33)
        # Mesma ordenação da página da fila e parâmetros do estabelecimento.
        query, params = connection.queries[-1]
        self.assertIn("ORDER BY joined_at ASC, id ASC", query)
        self.assertEqual(params, (3, 3))

    def test_unknown_establishment(self):
        response = self.get(FakeConnection(None, []))
        self.assertEqual(response.status_code, 404)


if __name__ == "__main__":
    unittest.main()
