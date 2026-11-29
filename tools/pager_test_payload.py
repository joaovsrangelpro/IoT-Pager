#!/usr/bin/env python3
"""Gerador local de linhas RX para o diagnóstico do pager."""
import argparse
from pathlib import Path
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from lora_protocol import CALL_SECONDS, DOWNLINK_PORT, encode_snapshot


STATES = ("available", "waiting", "served", "cancelled", "unavailable",
          "stale", "invalid", "expired")


def make_frame(state, establishment, entry=None, position=1, groups=3, timestamp=None,
               timeout=CALL_SECONDS, nonce=1, age=0, wait=None):
    epoch = int(time.time()) if timestamp is None else timestamp
    wire = state
    if state == "stale":
        wire, epoch = "waiting", epoch - 3600
    elif state == "invalid":
        wire = "waiting"
    elif state == "expired":
        # Representa uma chamada que era válida ao sair do servidor, mas
        # chegou após o prazo. O backend atual já retornaria available.
        wire, epoch = "served", epoch - timeout - 1
    if entry is None:
        entry = 0 if wire in {"available", "unavailable"} else 42
    if wire != "waiting":
        position, wait = 0, None
    payload = encode_snapshot(establishment, entry, wire, position, groups, wait,
                              epoch, age if wire == "served" else 0, nonce,
                              call_timeout=timeout)
    if state == "invalid":
        payload = payload[:-1] + bytes([payload[-1] ^ 1])
    return f"RX:{payload.hex().upper()}:{DOWNLINK_PORT}:-70:4"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("state", choices=STATES)
    parser.add_argument("--establishment", type=int, default=1)
    parser.add_argument("--entry", type=int)
    parser.add_argument("--position", type=int, default=1)
    parser.add_argument("--groups", type=int, default=3)
    parser.add_argument("--timestamp", type=int, help="horário Unix de referência, padrão agora")
    parser.add_argument("--timeout", type=int, default=CALL_SECONDS)
    parser.add_argument("--nonce", type=int, default=1)
    parser.add_argument("--age", type=int, default=0, help="idade da chamada no snapshot")
    parser.add_argument("--wait", type=int, help="estimativa de espera em minutos")
    args = parser.parse_args()
    try:
        print(make_frame(**vars(args)))
    except ValueError as exc:
        parser.exit(2, f"{exc}\n")


if __name__ == "__main__":
    main()
