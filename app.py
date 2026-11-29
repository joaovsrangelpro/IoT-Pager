from flask import Flask, abort, jsonify, redirect, render_template, request, url_for
from psycopg.errors import UniqueViolation

import db
import lora_protocol


app = Flask(__name__)


@app.route("/")
def index():
    connection = db.connect_db()

    try:
        establishments = connection.execute(
            """
            SELECT id, name
            FROM public.iot_pager_establishment
            ORDER BY name, id
            """
        ).fetchall()
    finally:
        connection.close()

    return render_template(
        "index.html",
        establishments=establishments,
        message=request.args.get("message"),
        error=request.args.get("error"),
    )


@app.route("/establishments/new", methods=["GET", "POST"])
def register_establishment():
    error = None
    success = None
    name = ""

    if request.method == "POST":
        name = request.form.get("name", "").strip()

        if not name:
            error = "Informe o nome do estabelecimento."
        else:
            connection = db.connect_db()

            try:
                connection.execute(
                    """
                    INSERT INTO public.iot_pager_establishment (name)
                    VALUES (%s)
                    """,
                    (name,),
                )
                connection.commit()
            finally:
                connection.close()

            success = "Estabelecimento cadastrado com sucesso."
            name = ""

    return render_template(
        "new_establishment.html",
        error=error,
        success=success,
        name=name,
    )


@app.route(
    "/establishments/<int:establishment_id>/edit",
    methods=["GET", "POST"],
)
def edit_establishment(establishment_id):
    connection = db.connect_db()

    try:
        establishment = connection.execute(
            """
            SELECT id, name
            FROM public.iot_pager_establishment
            WHERE id = %s
            """,
            (establishment_id,),
        ).fetchone()

        if establishment is None:
            abort(404, description="Estabelecimento não encontrado.")

        error = None
        success = None
        name = establishment[1]

        if request.method == "POST":
            name = request.form.get("name", "").strip()

            if not name:
                error = "Informe o nome do estabelecimento."
            else:
                connection.execute(
                    """
                    UPDATE public.iot_pager_establishment
                    SET name = %s
                    WHERE id = %s
                    """,
                    (name, establishment_id),
                )
                connection.commit()
                success = "Estabelecimento atualizado com sucesso."

        return render_template(
            "edit_establishment.html",
            establishment_id=establishment_id,
            name=name,
            error=error,
            success=success,
        )
    finally:
        connection.close()


@app.post("/establishments/<int:establishment_id>/delete")
def delete_establishment(establishment_id):
    connection = db.connect_db()

    try:
        establishment = connection.execute(
            """
            SELECT id, name
            FROM public.iot_pager_establishment
            WHERE id = %s
            """,
            (establishment_id,),
        ).fetchone()

        if establishment is None:
            abort(404, description="Estabelecimento não encontrado.")

        waiting_entries = connection.execute(
            """
            SELECT COUNT(*)
            FROM public.iot_pager_queue_entry
            WHERE establishment_id = %s
              AND status = 'waiting'
            """,
            (establishment_id,),
        ).fetchone()[0]

        if waiting_entries > 0:
            return redirect(
                url_for(
                    "index",
                    error=(
                        "O estabelecimento não pode ser excluído porque "
                        "possui pessoas aguardando na fila."
                    ),
                )
            )

        connection.execute(
            """
            DELETE FROM public.iot_pager_queue_entry
            WHERE establishment_id = %s
            """,
            (establishment_id,),
        )
        connection.execute(
            """
            DELETE FROM public.iot_pager_establishment
            WHERE id = %s
            """,
            (establishment_id,),
        )
        connection.commit()

        return redirect(
            url_for(
                "index",
                message=f"{establishment[1]} foi excluído com sucesso.",
            )
        )
    finally:
        connection.close()


@app.route(
    "/establishments/<int:establishment_id>/queue/new",
    methods=["GET", "POST"],
)
def register_queue_entry(establishment_id):
    connection = db.connect_db()

    try:
        establishment = connection.execute(
            """
            SELECT id, name
            FROM public.iot_pager_establishment
            WHERE id = %s
            """,
            (establishment_id,),
        ).fetchone()

        if establishment is None:
            abort(404, description="Estabelecimento não encontrado.")

        users = connection.execute(
            """
            SELECT id, nome, cpf
            FROM public.clientes
            ORDER BY nome, id
            """
        ).fetchall()
        error = None
        success = None
        selected_user_id = None
        party_size_text = ""
        lora_modem_text = ""

        if request.method == "POST":
            party_size_text = request.form.get("party_size", "").strip()
            lora_modem_text = request.form.get("lora_modem_id", "").strip()
            lora_modem_id = None
            lora_modem_error = None

            if lora_modem_text:
                try:
                    lora_modem_id = lora_protocol.normalize_modem_id(
                        lora_modem_text
                    )
                except ValueError as exc:
                    lora_modem_error = str(exc)

            try:
                selected_user_id = int(request.form.get("user_id", ""))
            except ValueError:
                user = None
            else:
                user = connection.execute(
                    """
                    SELECT id, nome, cpf
                    FROM public.clientes
                    WHERE id = %s
                    """,
                    (selected_user_id,),
                ).fetchone()

            try:
                party_size = int(party_size_text)
            except ValueError:
                party_size = None

            if user is None:
                error = "Selecione um usuário válido."
            elif party_size is None or party_size <= 0:
                error = "Informe uma quantidade de pessoas maior que zero."
            elif lora_modem_error:
                error = lora_modem_error
            elif connection.execute(
                """
                SELECT id
                FROM public.iot_pager_queue_entry
                WHERE user_id = %s
                  AND establishment_id = %s
                  AND status = 'waiting'
                """,
                (selected_user_id, establishment_id),
            ).fetchone() is not None:
                error = "Este usuário já está aguardando nesta fila."
            elif lora_modem_id and connection.execute(
                """
                SELECT id
                FROM public.iot_pager_queue_entry
                WHERE lora_modem_id = %s
                  AND status = 'waiting'
                """,
                (lora_modem_id,),
            ).fetchone() is not None:
                error = "Este pager já está em uso por outra entrada aguardando."
            else:
                try:
                    connection.execute(
                        """
                        INSERT INTO public.iot_pager_queue_entry (
                            user_id,
                            establishment_id,
                            party_size,
                            lora_modem_id
                        )
                        VALUES (%s, %s, %s, %s)
                        """,
                        (
                            selected_user_id,
                            establishment_id,
                            party_size,
                            lora_modem_id,
                        ),
                    )
                    connection.commit()
                except UniqueViolation as exc:
                    connection.rollback()
                    if exc.diag.constraint_name == (
                        "iot_pager_queue_entry_one_waiting_per_modem"
                    ):
                        error = (
                            "Este pager já está em uso por outra entrada "
                            "aguardando."
                        )
                    else:
                        error = "Este usuário já está aguardando nesta fila."
                else:
                    success = (
                        f"{user[1]} entrou na fila de {establishment[1]} "
                        f"com {party_size} pessoa(s)."
                    )
                    selected_user_id = None
                    party_size_text = ""
                    lora_modem_text = ""

        return render_template(
            "new_queue_entry.html",
            establishment=establishment,
            users=users,
            error=error,
            success=success,
            selected_user_id=selected_user_id,
            party_size=party_size_text,
            lora_modem_id=lora_modem_text,
        )
    finally:
        connection.close()


@app.route("/establishments/<int:establishment_id>/queue")
def view_queue(establishment_id):
    connection = db.connect_db()

    try:
        establishment = connection.execute(
            """
            SELECT id, name
            FROM public.iot_pager_establishment
            WHERE id = %s
            """,
            (establishment_id,),
        ).fetchone()

        if establishment is None:
            abort(404, description="Estabelecimento não encontrado.")

        entries = connection.execute(
            """
            SELECT
                queue_entry.id,
                shared_user.nome,
                queue_entry.party_size,
                TO_CHAR(
                    queue_entry.joined_at AT TIME ZONE 'America/Sao_Paulo',
                    'HH24:MI'
                ),
                queue_entry.lora_modem_id
            FROM public.iot_pager_queue_entry AS queue_entry
            JOIN public.clientes AS shared_user
              ON shared_user.id = queue_entry.user_id
            WHERE queue_entry.establishment_id = %s
              AND queue_entry.status = 'waiting'
            ORDER BY queue_entry.joined_at ASC, queue_entry.id ASC
            """,
            (establishment_id,),
        ).fetchall()

        return render_template(
            "queue.html",
            establishment=establishment,
            entries=entries,
            message=request.args.get("message"),
            error=request.args.get("error"),
        )
    finally:
        connection.close()


@app.route(
    "/establishments/<int:establishment_id>/queue/<int:entry_id>/edit",
    methods=["GET", "POST"],
)
def edit_queue_entry(establishment_id, entry_id):
    connection = db.connect_db()

    try:
        entry = connection.execute(
            """
            SELECT
                queue_entry.id,
                queue_entry.party_size,
                queue_entry.status,
                shared_user.nome,
                establishment.name
            FROM public.iot_pager_queue_entry AS queue_entry
            JOIN public.clientes AS shared_user
              ON shared_user.id = queue_entry.user_id
            JOIN public.iot_pager_establishment AS establishment
              ON establishment.id = queue_entry.establishment_id
            WHERE queue_entry.id = %s
              AND queue_entry.establishment_id = %s
            """,
            (entry_id, establishment_id),
        ).fetchone()

        if entry is None:
            abort(404, description="Entrada na fila não encontrada.")

        if entry[2] != "waiting":
            abort(
                400,
                description="Somente entradas aguardando podem ser alteradas.",
            )

        error = None
        party_size_text = str(entry[1])

        if request.method == "POST":
            party_size_text = request.form.get("party_size", "").strip()

            try:
                party_size = int(party_size_text)
            except ValueError:
                party_size = None

            if party_size is None or party_size <= 0:
                error = "Informe uma quantidade de pessoas maior que zero."
            else:
                updated_entry = connection.execute(
                    """
                    UPDATE public.iot_pager_queue_entry
                    SET party_size = %s
                    WHERE id = %s
                      AND establishment_id = %s
                      AND status = 'waiting'
                    RETURNING id
                    """,
                    (party_size, entry_id, establishment_id),
                ).fetchone()

                if updated_entry is None:
                    abort(
                        400,
                        description=(
                            "A entrada não está mais aguardando e não pode "
                            "ser alterada."
                        ),
                    )

                connection.commit()
                return redirect(
                    url_for(
                        "view_queue",
                        establishment_id=establishment_id,
                        message="Quantidade atualizada com sucesso.",
                    )
                )

        return render_template(
            "edit_queue_entry.html",
            entry=entry,
            establishment_id=establishment_id,
            party_size=party_size_text,
            error=error,
        )
    finally:
        connection.close()


@app.post(
    "/establishments/<int:establishment_id>/queue/<int:entry_id>/serve"
)
def serve_queue_entry(establishment_id, entry_id):
    connection = db.connect_db()

    try:
        entry = connection.execute(
            """
            SELECT status
            FROM public.iot_pager_queue_entry
            WHERE id = %s
              AND establishment_id = %s
            """,
            (entry_id, establishment_id),
        ).fetchone()

        if entry is None:
            abort(404, description="Entrada na fila não encontrada.")

        if entry[0] != "waiting":
            abort(
                400,
                description="Somente entradas aguardando podem receber baixa.",
            )

        updated_entry = connection.execute(
            """
            UPDATE public.iot_pager_queue_entry
            SET status = 'served'
            WHERE id = %s
              AND establishment_id = %s
              AND status = 'waiting'
            RETURNING id
            """,
            (entry_id, establishment_id),
        ).fetchone()

        if updated_entry is None:
            abort(
                400,
                description="A entrada não está mais aguardando.",
            )

        connection.commit()

        return redirect(
            url_for(
                "view_queue",
                establishment_id=establishment_id,
                message="Entrada finalizada com sucesso.",
            )
        )
    finally:
        connection.close()


@app.post(
    "/establishments/<int:establishment_id>/queue/<int:entry_id>/cancel"
)
def cancel_queue_entry(establishment_id, entry_id):
    connection = db.connect_db()

    try:
        entry = connection.execute(
            """
            SELECT status
            FROM public.iot_pager_queue_entry
            WHERE id = %s
              AND establishment_id = %s
            """,
            (entry_id, establishment_id),
        ).fetchone()

        if entry is None:
            abort(404, description="Entrada na fila não encontrada.")

        if entry[0] != "waiting":
            abort(
                400,
                description="Somente entradas aguardando podem ser canceladas.",
            )

        updated_entry = connection.execute(
            """
            UPDATE public.iot_pager_queue_entry
            SET status = 'cancelled'
            WHERE id = %s
              AND establishment_id = %s
              AND status = 'waiting'
            RETURNING id
            """,
            (entry_id, establishment_id),
        ).fetchone()

        if updated_entry is None:
            abort(
                400,
                description="A entrada não está mais aguardando.",
            )

        connection.commit()

        return redirect(
            url_for(
                "view_queue",
                establishment_id=establishment_id,
                message="Entrada cancelada com sucesso.",
            )
        )
    finally:
        connection.close()


@app.route("/establishments/<int:establishment_id>/lora/downlinks")
def lora_downlinks(establishment_id):
    """Estado atual de cada pager do estabelecimento, pronto para o TTN.

    Para cada pager (lora_modem_id), considera somente a entrada mais recente
    dele, em qualquer estabelecimento; assim, um pager reaproveitado não
    recebe o estado de um cliente anterior. O gateway (Node-RED) publica
    cada item em ``topic`` com ``body`` após mudanças na fila. O ESP32 nunca
    consulta o PostgreSQL.
    """
    connection = db.connect_db()

    try:
        establishment = connection.execute(
            """
            SELECT id, name
            FROM public.iot_pager_establishment
            WHERE id = %s
            """,
            (establishment_id,),
        ).fetchone()

        if establishment is None:
            abort(404, description="Estabelecimento não encontrado.")

        rows = connection.execute(
            """
            WITH latest AS (
                SELECT DISTINCT ON (lora_modem_id)
                    id, establishment_id, lora_modem_id, status
                FROM public.iot_pager_queue_entry
                WHERE lora_modem_id IS NOT NULL
                ORDER BY lora_modem_id, joined_at DESC, id DESC
            ),
            ranked AS (
                SELECT
                    id,
                    ROW_NUMBER() OVER (ORDER BY joined_at ASC, id ASC)
                        AS position
                FROM public.iot_pager_queue_entry
                WHERE establishment_id = %s
                  AND status = 'waiting'
            )
            SELECT
                latest.id,
                latest.lora_modem_id,
                latest.status::text,
                COALESCE(ranked.position, 0)
            FROM latest
            LEFT JOIN ranked ON ranked.id = latest.id
            WHERE latest.establishment_id = %s
            ORDER BY latest.id
            """,
            (establishment_id, establishment_id),
        ).fetchall()
    finally:
        connection.close()

    downlinks = []
    errors = []

    for entry_id, modem_id, status, position in rows:
        try:
            payload = lora_protocol.encode_queue_update(
                establishment_id, entry_id, position, status
            )
            message = lora_protocol.ttn_downlink(modem_id, payload)
        except ValueError as exc:
            errors.append({"entry_id": entry_id, "error": str(exc)})
            continue

        downlinks.append(
            {
                "entry_id": entry_id,
                "lora_modem_id": modem_id,
                "status": status,
                "position": position,
                "payload_hex": payload.hex().upper(),
                "topic": message["topic"],
                "body": message["body"],
            }
        )

    return jsonify(
        {
            "establishment_id": establishment_id,
            "downlinks": downlinks,
            "errors": errors,
        }
    )


if __name__ == "__main__":
    app.run(debug=True)
