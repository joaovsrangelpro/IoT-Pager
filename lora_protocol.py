"""Contrato das mensagens LoRaWAN entre o backend e o pager (versão 1).

Espelha ``esp32/src/pager_protocol.cpp``. O backend não fala com o rádio:
ele gera o payload e a mensagem ``down/push`` do The Things Stack (TTN), e o
gateway do projeto (Node-RED/MQTT, como na prática 07) faz a publicação.

Downlink "atualização da fila" (13 bytes, big-endian, porta 10):
    0       0x01
    1..4    establishment_id
    5..8    iot_pager_queue_entry.id
    9..10   posição na fila (1 = próximo; 0 quando não aguarda)
    11      status: 0 waiting, 1 served, 2 cancelled
    12      CRC-8 (polinômio 0x07, inicial 0x00) dos bytes 0..11

O destino é o ``lora_modem_id`` da entrada: o ID do dispositivo no TTN, que
é o número da etiqueta do modem (ex.: ``44098``). O TTN só entrega o
downlink àquele modem, cifrado com as chaves de sessão dele.

Uplink "presença" do pager (11 bytes, porta 10):
    0       0x81
    1..4    establishment_id
    5..8    último queue_entry.id recebido (0 se nenhum)
    9       motivo: 0 entrada no modo LoRa, 1 sinal de vida
    10      CRC-8 dos bytes 0..9
"""

import base64
import os
import re
import struct

QUEUE_UPDATE_TYPE = 0x01
HELLO_TYPE = 0x81
DOWNLINK_PORT = 10
UPLINK_PORT = 10

# Valores do ENUM public.iot_pager_queue_status, na ordem do firmware.
STATUS_CODES = {"waiting": 0, "served": 1, "cancelled": 2}
V2_STATUS_CODES = {**STATUS_CODES, "available": 3, "unavailable": 4}
V2_REASONS = {0x82: "boot", 0x83: "heartbeat", 0x84: "recovery"}
BIGINT_MAX = 2**63 - 1
MIN_EPOCH = 1700000000
CALL_SECONDS = 120
MAX_CALL_SECONDS = 511
UNKNOWN_WAIT = 255

# Regras de ID de dispositivo do The Things Stack: 3 a 36 caracteres,
# minúsculas, dígitos e hífens isolados entre eles.
_MODEM_ID_PATTERN = re.compile(r"^[a-z0-9](?:-?[a-z0-9]){2,35}$")
_UINT32_MAX = 0xFFFFFFFF


def crc8(data):
    crc = 0
    for byte in data:
        crc ^= byte
        for _ in range(8):
            if crc & 0x80:
                crc = ((crc << 1) ^ 0x07) & 0xFF
            else:
                crc = (crc << 1) & 0xFF
    return crc


def normalize_modem_id(text):
    """Valida o ID do modem (device_id no TTN, número da etiqueta)."""
    cleaned = (text or "").strip().lower()
    if len(cleaned) > 36 or not _MODEM_ID_PATTERN.fullmatch(cleaned):
        raise ValueError(
            "Informe o ID do modem LoRa como na etiqueta (ex.: 44098): "
            "3 a 36 letras minúsculas, dígitos ou hífens."
        )
    return cleaned


def encode_queue_update(establishment_id, entry_id, position, status):
    if status not in STATUS_CODES:
        raise ValueError(f"Status desconhecido: {status!r}")
    for name, value in (
        ("establishment_id", establishment_id),
        ("entry_id", entry_id),
    ):
        if not 0 <= value <= _UINT32_MAX:
            raise ValueError(f"{name} fora do intervalo de 32 bits: {value}")
    if not 0 <= position <= 0xFFFF:
        raise ValueError(f"Posição fora do intervalo de 16 bits: {position}")

    payload = struct.pack(
        ">BIIHB",
        QUEUE_UPDATE_TYPE,
        establishment_id,
        entry_id,
        position,
        STATUS_CODES[status],
    )
    return payload + bytes([crc8(payload)])


def decode_hello(payload):
    """Decodifica o uplink de presença. Retorna None se for inválido."""
    if len(payload) != 11 or payload[0] != HELLO_TYPE:
        return None
    if payload[9] > 1 or crc8(payload[:10]) != payload[10]:
        return None
    _, establishment_id, entry_id, reason = struct.unpack(">BIIB", payload[:10])
    return {
        "establishment_id": establishment_id,
        "last_entry_id": entry_id,
        "reason": "boot" if reason == 0 else "heartbeat",
    }


def encode_snapshot(establishment_id, entry_id, status, position, groups,
                    wait_minutes, server_epoch, served_age, nonce, *, call_timeout=None):
    timeout = CALL_SECONDS if call_timeout is None else call_timeout
    fields = (
        (establishment_id, 1, BIGINT_MAX),
        (entry_id, 0, BIGINT_MAX),
        (position, 0, 65535),
        (groups, 0, 65535),
        (server_epoch, MIN_EPOCH, _UINT32_MAX),
        (served_age, 0, MAX_CALL_SECONDS - 1),
        (timeout, 1, MAX_CALL_SECONDS),
        (nonce, 1, _UINT32_MAX),
    )
    if any(type(value) is not int or not low <= value <= high
           for value, low, high in fields):
        raise ValueError("Campos do snapshot fora do intervalo.")
    if (
        status not in V2_STATUS_CODES
        or (status not in {"available", "unavailable"} and entry_id == 0)
        or (status == "unavailable" and entry_id != 0)
        or (status == "served" and served_age >= timeout)
        or (status == "waiting" and not 1 <= position <= groups)
        or (status != "waiting" and (position or wait_minutes is not None))
        or (status != "served" and served_age)
        or (wait_minutes is not None
            and (type(wait_minutes) is not int or not 0 <= wait_minutes < UNKNOWN_WAIT))
    ):
        raise ValueError("Estado da fila inconsistente.")
    timing = UNKNOWN_WAIT if wait_minutes is None else wait_minutes
    packed_age = 0
    if status == "served":
        timing = 0x80 | (timeout >> 7)
        packed_age = ((timeout & 0x7F) << 9) | served_age
    payload = struct.pack(
        ">BQQHHBIHI", 0x20 | V2_STATUS_CODES[status], establishment_id,
        entry_id, position, groups, timing, server_epoch, packed_age, nonce,
    )
    return payload + bytes([crc8(payload)])


def decode_presence(payload, port):
    if port != UPLINK_PORT or len(payload) != 14 or payload[0] not in V2_REASONS:
        return None
    if crc8(payload[:-1]) != payload[-1]:
        return None
    kind, establishment_id, nonce = struct.unpack(">BQI", payload[:-1])
    if not 1 <= establishment_id <= BIGINT_MAX or not nonce:
        return None
    return {"establishment_id": str(establishment_id), "nonce": nonce,
            "reason": V2_REASONS[kind]}


def ttn_app_id():
    app_id = os.environ.get("TTN_APP_ID", "iot")
    if not re.fullmatch(r"[a-z0-9][a-z0-9-]{1,35}(?:@[a-z0-9][a-z0-9-]{1,35})?", app_id):
        raise ValueError("TTN_APP_ID inválido.")
    return app_id


def ttn_downlink(modem_id, payload, *, replace=False):
    """Monta o tópico e o corpo ``down/push`` do The Things Stack.

    ``TTN_APP_ID`` define o aplicativo (padrão ``iot``, como na prática 07).
    """
    app_id = ttn_app_id()
    device_id = normalize_modem_id(modem_id)
    action = "replace" if replace else "push"
    return {
        "topic": f"v3/{app_id}/devices/{device_id}/down/{action}",
        "body": {
            "downlinks": [
                {
                    "f_port": DOWNLINK_PORT,
                    "frm_payload": base64.b64encode(payload).decode("ascii"),
                    "priority": "HIGH",
                }
            ]
        },
    }
