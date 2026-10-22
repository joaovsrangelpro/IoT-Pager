# IoT Pager

Sistema web para controle de filas em restaurantes e estandes.

## Tecnologias

- Python
- Flask
- SQLite
- HTML com templates Jinja
- CSS

## Requisitos

- Python 3.9 ou superior

## Instalação

Crie e ative um ambiente virtual:

```bash
python3 -m venv .venv
source .venv/bin/activate
```

No Windows, a ativação pode ser feita com:

```powershell
.venv\Scripts\activate
```

Instale as dependências:

```bash
pip install -r requirements.txt
```

## Banco de dados

Inicialize o banco SQLite:

```bash
python db.py
```

O banco será criado em `instance/pager.sqlite3`.

## Execução

Inicie a aplicação:

```bash
python app.py
```

Acesse `http://127.0.0.1:5000` no navegador.
