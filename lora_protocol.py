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
    if not _MODEM_ID_PATTERN.fullmatch(cleaned):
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
    if crc8(payload[:10]) != payload[10]:
        return None
    _, establishment_id, entry_id, reason = struct.unpack(">BIIB", payload[:10])
    return {
        "establishment_id": establishment_id,
        "last_entry_id": entry_id,
        "reason": "boot" if reason == 0 else "heartbeat",
    }


def ttn_downlink(modem_id, payload):
    """Monta o tópico e o corpo ``down/push`` do The Things Stack.

    ``TTN_APP_ID`` define o aplicativo (padrão ``iot``, como na prática 07).
    """
    app_id = os.environ.get("TTN_APP_ID", "iot")
    device_id = normalize_modem_id(modem_id)
    return {
        "topic": f"v3/{app_id}/devices/{device_id}/down/push",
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
