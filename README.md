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

## Pager LoRa

Ao adicionar alguém à fila, o campo opcional **Pager** recebe o ID da etiqueta
do modem LoRa (o `device_id` no TTN, ex.: `44098`), salvo em `lora_modem_id`.
Um pager só pode estar em uma entrada aguardando por vez. Rode `python db.py`
para criar o índice que garante isso no banco.

`GET /establishments/<id>/lora/downlinks` devolve, em JSON, o downlink atual
de cada pager do estabelecimento (tópico e corpo `down/push` do TTN). O gateway
(Node-RED) publica essas mensagens; o ESP32 não acessa o banco. O contrato, os
modos Wi-Fi/LoRa do firmware e o e-paper estão em
[esp32/MODOS_WIFI_LORA.md](esp32/MODOS_WIFI_LORA.md).

Testes do backend e do protocolo:

```bash
python -m unittest discover -s tests
```

## ESP32-S3 — servidor de configurações

A pasta `esp32/` contém um projeto independente do Flask, usando PlatformIO,
Arduino e Wokwi. O `platformio.ini` original das aulas está preservado na raiz.
O ambiente `meta3` mantém a plataforma pioarduino `55.03.30-2`, ESP32-S3,
compilação release, USB CDC e flash de 16 MB. O filtro compila apenas `src/main.cpp`.
Não depende de bibliotecas Arduino instaladas fora do projeto.

```text
esp32/
├── platformio.ini       configuração de compilação
├── partitions.csv      tabela oficial Arduino-ESP32 para 16 MB
├── merge_firmware.py   combina bootloader, partições e aplicação
├── diagram.json        placa ESP32-S3 com flash de 16 MB e serial USB
├── wokwi.toml          firmware e encaminhamento da porta HTTP
├── MIGRACAO_ESP32S3.md placa física: ambiente esp32s3, Wi-Fi real e testes
├── MODOS_WIFI_LORA.md  modos Wi-Fi/AP e LoRa, e-paper e contrato LoRa
├── include/wifi_secrets.example.h  modelo de credenciais (copiar para wifi_secrets.h)
└── src/main.cpp        Wi-Fi, formulário HTTP e configurações NVS
```

Para gravar na placa física, use o ambiente padrão `esp32s3` (`pio run -e esp32s3 -t upload`)
e siga [esp32/MIGRACAO_ESP32S3.md](esp32/MIGRACAO_ESP32S3.md). As instruções abaixo tratam do Wokwi.

Abra **a pasta `esp32/`** no VS Code com as extensões **PlatformIO IDE** e
**Wokwi for VS Code**. No terminal do PlatformIO, compile:

```bash
pio run -e meta3
```

A compilação gera `.pio/build/meta3/firmware.bin`, `firmware.elf` e
`firmware.merged.bin`. O script de merge usa os offsets reais do PlatformIO,
e o Wokwi carrega a imagem completa. Binários e caches não são versionados.

A plataforma das aulas pode emitir `No such option '--ng'` no relatório
auxiliar de tamanho ao instalar versões recentes de `esp-idf-size`.
Essa mensagem não impede o build: confira `[SUCCESS]`, a checagem principal
de RAM/flash e a geração dos três arquivos acima.

Na paleta de comandos, execute **Wokwi: Start Simulator**. Se solicitado,
ative a licença com **Wokwi: Request a New License** e siga a autenticação
no navegador. Com a simulação visível e o Wi-Fi conectado, abra
`http://localhost:8180`. O TOML encaminha essa porta para a porta 80 do ESP32.

Rotas do dispositivo:

- `GET /`: formulário com os valores atuais.
- `POST /config`: recebe `device_name` (1–32 caracteres) e `establishment_id`
  (inteiro de 1 a 4294967295). Retorna 400 se inválido, 500 se a NVS falhar
  ou redireciona para `/` após salvar.
- `GET /status`: estado do Wi-Fi, nome e ID atuais em texto simples. O cabeçalho
  `X-Uptime-Ms` informa o tempo desde o boot para conferir a reinicialização.
- `POST /restart`: responde e agenda `ESP.restart()` após um segundo, sem apagar NVS.

Os valores padrão são `ESP32-01` e estabelecimento `1`. `Preferences` grava
os dois campos juntos na chave `config` do namespace `pager` na NVS.
O LittleFS permanece configurado como nas aulas, mas não é utilizado pelo firmware.

Para testar persistência, salve `Pager-Teste-2` e estabelecimento `3`, confira
`/status` e clique em **Reiniciar ESP32** na página principal. Mantenha o Wokwi
visível e aguarde as mensagens de reinicialização, recuperação da NVS e conexão
Wi-Fi no monitor serial. Atualize `/status`: os mesmos valores devem aparecer.
Esse botão reinicia o microcontrolador dentro da sessão atual.

Atualizar `/status` apenas consulta os valores; não reinicia o dispositivo.
O botão verde **Restart the simulation** reinicia a simulação inteira e pode
recarregar a imagem original, descartando as gravações da sessão. Esse problema
é relatado na [discussão Wokwi #1142](https://github.com/wokwi/wokwi-features/issues/1142).
Não foi encontrada uma opção oficial de persistência NVS entre sessões na
documentação da extensão 4.1.0. O teste com `ESP.restart()` deve ser separado
do teste de parar e abrir uma nova simulação ou recompilar o firmware.

Referências: [Wokwi + PlatformIO](https://docs.wokwi.com/vscode/platformio),
[ESP32 HTTP Server oficial](https://github.com/wokwi/esp32-http-server) e
[Preferences](https://docs.espressif.com/projects/arduino-esp32/en/latest/api/preferences.html).
O diagrama foi criado conforme a documentação, adaptado para ESP32-S3;
o firmware de configurações foi escrito para este projeto.
