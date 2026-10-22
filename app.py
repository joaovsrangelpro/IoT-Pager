from flask import Flask, render_template, request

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


if __name__ == "__main__":
    app.run(debug=True)
