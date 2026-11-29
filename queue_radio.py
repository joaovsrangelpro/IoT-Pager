"""Leitura coerente da fila para o gateway LoRaWAN."""
import lora_protocol


SNAPSHOT_SQL = """
    WITH requested AS (
        SELECT * FROM unnest(%s::text[], %s::bigint[], %s::bigint[])
            AS binding(device_id, establishment_id, nonce)
    ),
    active_establishments AS (
        SELECT DISTINCT establishment_id FROM requested
    ),
    ranked AS (
        SELECT id, establishment_id,
               ROW_NUMBER() OVER (
                   PARTITION BY establishment_id ORDER BY joined_at ASC, id ASC
               ) AS position,
               COUNT(*) OVER (PARTITION BY establishment_id) AS groups,
               SUM(party_size) OVER (PARTITION BY establishment_id) AS people
        FROM public.iot_pager_queue_entry
        JOIN active_establishments USING (establishment_id)
        WHERE status = 'waiting'
    ),
    totals AS (
        SELECT establishment_id, MAX(groups) AS groups, MAX(people) AS people
        FROM ranked
        GROUP BY establishment_id
    ),
    recent_services AS (
        SELECT id, establishment_id,
               EXTRACT(EPOCH FROM (
                   served_at - LAG(served_at) OVER (
                       PARTITION BY establishment_id ORDER BY served_at, id
                   )
               )) AS interval_seconds
        FROM public.iot_pager_queue_entry
        JOIN active_establishments USING (establishment_id)
        WHERE status = 'served' AND served_at >= statement_timestamp() - INTERVAL '30 days'
          AND served_at >= joined_at AND served_at <= statement_timestamp()
    ),
    service_rate AS (
        SELECT establishment_id, AVG(interval_seconds) AS seconds_per_group
        FROM recent_services
        WHERE interval_seconds BETWEEN 1 AND 1800
        GROUP BY establishment_id
        HAVING COUNT(*) >= 3
    )
    SELECT requested.device_id, requested.establishment_id, requested.nonce,
           latest.id, latest.status::text,
           CASE WHEN latest.served_at >= latest.joined_at
                     AND latest.served_at <= statement_timestamp()
                THEN FLOOR(EXTRACT(EPOCH FROM latest.served_at))::bigint END,
           COALESCE(ranked.position, 0), COALESCE(totals.groups, 0),
           COALESCE(totals.people, 0), service_rate.seconds_per_group,
           FLOOR(EXTRACT(EPOCH FROM statement_timestamp()))::bigint
    FROM requested
    LEFT JOIN LATERAL (
        SELECT id, establishment_id, status, served_at, joined_at
        FROM public.iot_pager_queue_entry
        WHERE LOWER(BTRIM(lora_modem_id)) = requested.device_id
        ORDER BY joined_at DESC, id DESC
        LIMIT 1
    ) AS latest ON latest.establishment_id = requested.establishment_id
    LEFT JOIN ranked ON ranked.id = latest.id
    LEFT JOIN totals ON totals.establishment_id = requested.establishment_id
    LEFT JOIN service_rate ON service_rate.establishment_id = requested.establishment_id
    JOIN public.iot_pager_establishment AS establishment ON establishment.id = requested.establishment_id
    ORDER BY requested.device_id
"""


def binding(device_id, establishment_id, nonce):
    if type(device_id) is not str or type(establishment_id) is not str:
        raise ValueError("Identificação do pager inválida.")
    if not (establishment_id.isascii() and establishment_id.isdecimal()
            and len(establishment_id) <= 19 and 1 <= int(establishment_id) <= lora_protocol.BIGINT_MAX):
        raise ValueError("Estabelecimento inválido.")
    if type(nonce) is not int or not 1 <= nonce <= 0xFFFFFFFF:
        raise ValueError("Nonce inválido.")
    device = lora_protocol.normalize_modem_id(device_id)
    if device != device_id:
        raise ValueError("Use o device_id original do TTN.")
    return device, int(establishment_id), nonce


def downlink(row):
    (device, establishment, nonce, entry_id, status, served_epoch,
     position, groups, people, seconds_per_group, server_epoch) = row
    served_age = 0
    wait_minutes = None
    if status == "served":
        if served_epoch is None or server_epoch - served_epoch >= lora_protocol.CALL_SECONDS:
            status = "available"
        else:
            served_age = server_epoch - served_epoch
    elif status == "waiting" and seconds_per_group is not None:
        eta = round(seconds_per_group * position / 60)
        if eta < lora_protocol.UNKNOWN_WAIT:
            wait_minutes = eta

    status = status or "available"
    payload = lora_protocol.encode_snapshot(
        establishment, entry_id or 0, status, position, groups, wait_minutes,
        server_epoch, served_age, nonce,
    )
    message = lora_protocol.ttn_downlink(device, payload, replace=True)
    return {
        "lora_modem_id": device,
        "establishment_id": str(establishment),
        "entry_id": str(entry_id or 0),
        "status": status,
        "position": position,
        "groups": groups,
        "people": people,
        "wait_minutes": wait_minutes,
        "served_epoch": served_epoch if status == "served" else None,
        "server_epoch": server_epoch,
        "nonce": nonce,
        "payload_hex": payload.hex().upper(),
        **message,
    }


def snapshot(connection, bindings):
    rows = connection.execute(SNAPSHOT_SQL, tuple(map(list, zip(*bindings)))).fetchall()
    messages = []
    errors = []
    missing = {device for device, _, _ in bindings}
    for row in rows:
        missing.discard(row[0])
        try:
            messages.append(downlink(row))
        except ValueError as exc:
            errors.append({"lora_modem_id": row[0], "error": str(exc)})
    errors.extend({"lora_modem_id": device, "error": "Estabelecimento não encontrado."}
                  for device in sorted(missing))
    return {"downlinks": messages, "errors": errors}
