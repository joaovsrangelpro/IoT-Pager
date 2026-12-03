import random

from flask import Flask, abort, redirect, render_template, request, url_for
from psycopg.errors import UniqueViolation

import db


app = Flask(__name__)


def gerar_codigo_reserva(connection):
    """Sorteia um codigo de 5 digitos que nenhuma entrada aguardando esteja usando."""
    while True:
        codigo = str(random.randint(10000, 99999))
        em_uso = connection.execute(
            """
            SELECT id
            FROM public.iot_pager_queue_entry
            WHERE reservation_code = %s
              AND status = 'waiting'
            """,
            (codigo,),
        ).fetchone()
        if em_uso is None:
            return codigo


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
        lora_modem_id = ""

        if request.method == "POST":
            lora_modem_id = request.form.get("lora_modem_id", "").strip()
            party_size_text = request.form.get("party_size", "").strip()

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
            else:
                reservation_code = gerar_codigo_reserva(connection)
                try:
                    connection.execute(
                        """
                        INSERT INTO public.iot_pager_queue_entry (
                            user_id,
                            establishment_id,
                            party_size,
                            lora_modem_id,
                            reservation_code
                        )
                        VALUES (%s, %s, %s, %s, %s)
                        """,
                        (selected_user_id, establishment_id, party_size,
                         lora_modem_id or None, reservation_code),
                    )
                    connection.commit()
                except UniqueViolation:
                    connection.rollback()
                    error = "Este usuário já está aguardando nesta fila."
                else:
                    success = (
                        f"{user[1]} entrou na fila de {establishment[1]} "
                        f"com {party_size} pessoa(s). "
                        f"Código para o Telegram: {reservation_code}"
                    )
                    selected_user_id = None
                    party_size_text = ""
                    lora_modem_id = ""

        return render_template(
            "new_queue_entry.html",
            establishment=establishment,
            users=users,
            error=error,
            success=success,
            selected_user_id=selected_user_id,
            party_size=party_size_text,
            lora_modem_id=lora_modem_id,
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
                queue_entry.lora_modem_id,
                queue_entry.reservation_code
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
            SET status = 'served',
                served_at = NOW()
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


if __name__ == "__main__":
    app.run(debug=True)