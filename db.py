import os
from pathlib import Path

import psycopg


PROJECT_ROOT = Path(__file__).resolve().parent
SCHEMA_PATH = PROJECT_ROOT / "schema.sql"


def connect_db():
    variable_names = (
        "DB_HOST",
        "DB_PORT",
        "DB_NAME",
        "DB_USER",
        "DB_PASSWORD",
    )
    missing_variables = [
        name for name in variable_names if not os.environ.get(name)
    ]

    if missing_variables:
        missing_list = ", ".join(missing_variables)
        raise RuntimeError(
            f"Variáveis de banco ausentes: {missing_list}"
        )

    return psycopg.connect(
        host=os.environ["DB_HOST"],
        port=os.environ["DB_PORT"],
        dbname=os.environ["DB_NAME"],
        user=os.environ["DB_USER"],
        password=os.environ["DB_PASSWORD"],
        sslmode="require",
        connect_timeout=5,
    )


def init_db():
    connection = connect_db()

    try:
        schema = SCHEMA_PATH.read_text(encoding="utf-8")
        connection.execute(schema)
        connection.commit()
    finally:
        connection.close()


if __name__ == "__main__":
    init_db()
    print("Tabelas do IoT Pager inicializadas no PostgreSQL.")
