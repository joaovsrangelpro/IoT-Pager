# IoT Pager

Sistema web para controle de filas em restaurantes e estandes.

## Tecnologias

- Python
- Flask
- PostgreSQL
- HTML com templates Jinja
- CSS

## Requisitos

- Python 3.10 ou superior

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

## Configuração do PostgreSQL

Configure as variáveis de ambiente antes de iniciar a aplicação:

```bash
export DB_HOST=postgresql.janks.dev.br
export DB_PORT=5432
export DB_NAME=projeto
export DB_USER=iot
export DB_PASSWORD='sua-senha'
```

A conexão utiliza SSL obrigatório. A senha não deve ser adicionada ao
repositório.

Inicialize as tabelas do IoT Pager:

```bash
python db.py
```

Esse comando cria somente as tabelas `iot_pager_establishment` e
`iot_pager_queue_entry`. Os usuários são consultados da tabela compartilhada
`public.clientes`. Cada entrada se relaciona com `clientes.id` por `user_id`.
O formulário mostra nome e CPF, mas envia o ID. A aplicação não altera clientes.

O status da fila utiliza o ENUM PostgreSQL `public.iot_pager_queue_status`, com
os valores `waiting`, `served` e `cancelled`. A inicialização pode ser repetida
sem apagar registros existentes.

## Execução

Inicie a aplicação:

```bash
python app.py
```

Acesse `http://127.0.0.1:5000` no navegador.
