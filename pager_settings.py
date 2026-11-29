"""Configuração operacional e checagem local, sem imprimir valores de ambiente."""
import os
import re

from lora_protocol import CALL_SECONDS, MAX_CALL_SECONDS, ttn_app_id


def integer(name, default, low, high):
    text = os.environ.get(name, str(default))
    if not re.fullmatch(r"[0-9]{1,6}", text) or not low <= int(text) <= high:
        raise ValueError(f"{name} deve estar entre {low} e {high}.")
    return int(text)


def call_timeout():
    return integer("PAGER_CALL_TIMEOUT_SECONDS", CALL_SECONDS, 1, MAX_CALL_SECONDS)


def estimate_parameters():
    return (
        integer("PAGER_ETA_DAYS", 30, 1, 365),
        integer("PAGER_ETA_MIN_INTERVALS", 3, 1, 100),
        integer("PAGER_ETA_MAX_INTERVAL_SECONDS", 1800, 1, 3600),
    )


def downlink_mode():
    mode = os.environ.get("PAGER_DOWNLINK_MODE", "dry-run")
    if mode not in {"disabled", "dry-run", "push", "replace"}:
        raise ValueError("PAGER_DOWNLINK_MODE inválido.")
    if mode in {"push", "replace"}:
        if not os.environ.get("TTN_APP_ID"):
            raise ValueError("Informe TTN_APP_ID para publicação real.")
        ttn_app_id()
        if mode == "replace" and os.environ.get("PAGER_TTN_QUEUE_EXCLUSIVE") != "1":
            raise ValueError("Confirme PAGER_TTN_QUEUE_EXCLUSIVE=1 antes de usar replace.")
        if any(not re.fullmatch(r"[A-Za-z0-9_ -]{1,40}", os.environ.get(name, ""))
               for name in ("PAGER_TTN_REGION", "PAGER_TTN_UP_DR", "PAGER_TTN_RX2_DR")):
            raise ValueError("Informe região, DR de uplink e DR de RX2 medidos no TTN.")
        if os.environ.get("PAGER_TTN_CLASS") != "C":
            raise ValueError("Confirme a classe C do modem no TTN.")
        integer("PAGER_TTN_MAX_UP_BYTES", 0, 14, 255)
        integer("PAGER_TTN_MAX_DOWN_BYTES", 0, 33, 255)
    return mode


def check():
    for name in ("DB_HOST", "DB_PORT", "DB_NAME", "DB_USER", "DB_PASSWORD",
                 "PAGER_GATEWAY_TOKEN", "TTN_APP_ID", "PAGER_TTN_MQTT_HOST", "PAGER_BACKEND_URL"):
        print(f"{name} — {'presente' if os.environ.get(name) else 'ausente'}")
    valid = True
    for validate in (call_timeout, estimate_parameters, downlink_mode):
        try:
            result = validate()
        except ValueError as exc:
            print(f"Inválido — {exc}")
            valid = False
        else:
            if validate == downlink_mode:
                print(f"Gateway — {result}")
    db_configured = all(os.environ.get("DB_" + name) for name in ("HOST", "PORT", "NAME", "USER", "PASSWORD"))
    if db_configured:
        try:
            integer("DB_PORT", 0, 1, 65535)
        except ValueError as exc:
            print(f"Inválido — {exc}")
            db_configured = valid = False
    if os.environ.get("TTN_APP_ID"):
        try:
            ttn_app_id()
        except ValueError as exc:
            valid = False
            print(f"Inválido — {exc}")
    base = os.environ.get("PAGER_BACKEND_URL")
    host = os.environ.get("PAGER_TTN_MQTT_HOST")
    if base and not re.fullmatch(r"https?://[^\s/@?#]+/?", base):
        print("Inválido — PAGER_BACKEND_URL deve conter apenas a origem HTTP.")
        valid = False
    if host and not re.fullmatch(r"[A-Za-z0-9.-]+", host):
        print("Inválido — PAGER_TTN_MQTT_HOST requer host sem URL ou porta.")
        valid = False
    if valid and os.environ.get("PAGER_DOWNLINK_MODE") in {"push", "replace"}:
        identifier = os.environ.get("TTN_APP_ID")
        expected = {"PAGER_TTN_UPLINK_TOPIC": f"v3/{identifier}/devices/+/up",
                    "PAGER_TTN_EVENT_TOPIC": f"v3/{identifier}/devices/+/down/+"}
        mqtt_ready = bool(base and host and os.environ.get("PAGER_TTN_MQTT_READY") == "1"
                          and all(os.environ.get(key) == value for key, value in expected.items()))
        print("MQTT — " + ("parâmetros presentes; confira credenciais no editor"
                           if mqtt_ready else "configuração do Node-RED incompleta"))
    print("Fila Flask — " + ("configuração de banco presente" if db_configured else "aguardando acesso PostgreSQL"))
    print("API do gateway — " + ("configuração presente" if db_configured and valid and os.environ.get("PAGER_GATEWAY_TOKEN") else "configuração incompleta"))
    print("Protocolo local — disponível sem credenciais")
    print("Telegram/QR — URL no pager, opcional para a fila. Grafana — configuração própria.")
    return valid


if __name__ == "__main__":
    raise SystemExit(0 if check() else 1)
