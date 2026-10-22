from flask import Flask, abort, render_template, request

import db


app = Flask(__name__)


@app.route("/")
def index():
    return render_template("index.html")


@app.route("/users/new", methods=["GET", "POST"])
def register_user():
    error = None
    success = None
    name = ""

    if request.method == "POST":
        name = request.form.get("name", "").strip()

        if not name:
            error = "Informe o nome do usuário."
        else:
            connection = db.connect_db()

            try:
                connection.execute("INSERT INTO user (name) VALUES (?)", (name,))
                connection.commit()
            finally:
                connection.close()

            success = "Usuário cadastrado com sucesso."
            name = ""

    return render_template(
        "new_user.html",
        error=error,
        success=success,
        name=name,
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
                    "INSERT INTO establishment (name) VALUES (?)",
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
    "/establishments/<int:establishment_id>/queue/new",
    methods=["GET", "POST"],
)
def register_queue_entry(establishment_id):
    connection = db.connect_db()

    try:
        establishment = connection.execute(
            "SELECT id, name FROM establishment WHERE id = ?",
            (establishment_id,),
        ).fetchone()

        if establishment is None:
            abort(404, description="Estabelecimento não encontrado.")

        users = connection.execute(
            "SELECT id, name FROM user ORDER BY name, id"
        ).fetchall()
        error = None
        success = None
        selected_user_id = ""
        party_size_text = ""

        if request.method == "POST":
            selected_user_id = request.form.get("user_id", "")
            party_size_text = request.form.get("party_size", "").strip()

            try:
                user_id = int(selected_user_id)
            except ValueError:
                user = None
            else:
                user = connection.execute(
                    "SELECT id, name FROM user WHERE id = ?",
                    (user_id,),
                ).fetchone()

            try:
                party_size = int(party_size_text)
            except ValueError:
                party_size = None

            if user is None:
                error = "Selecione um usuário válido."
            elif party_size is None or party_size <= 0:
                error = "Informe uma quantidade de pessoas maior que zero."
            else:
                connection.execute(
                    """
                    INSERT INTO queue_entry (
                        user_id,
                        establishment_id,
                        party_size
                    )
                    VALUES (?, ?, ?)
                    """,
                    (user_id, establishment_id, party_size),
                )
                connection.commit()

                success = (
                    f"{user[1]} entrou na fila de {establishment[1]} "
                    f"com {party_size} pessoa(s)."
                )
                selected_user_id = ""
                party_size_text = ""

        return render_template(
            "new_queue_entry.html",
            establishment=establishment,
            users=users,
            error=error,
            success=success,
            selected_user_id=selected_user_id,
            party_size=party_size_text,
        )
    finally:
        connection.close()


if __name__ == "__main__":
    app.run(debug=True)
