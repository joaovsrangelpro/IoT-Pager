# IoT Pager

Sistema ENG4051 para filas em restaurantes e estandes, com pager LoRaWAN e monitoramento Grafana.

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

## Execução e arquitetura

Carregue as variáveis descritas em [DEPLOYMENT.md](DEPLOYMENT.md) e rode
`flask --app app run`. A interface local fica em `http://127.0.0.1:5000`.
O PostgreSQL oficial já está provisionado. A aplicação consulta
`public.clientes`, preserva os campos de reserva e Telegram e atualiza a fila.
O schema local serve para bancos isolados de desenvolvimento.

O campo **Pager** recebe o `device_id` do TTN, como na etiqueta do modem.
O Flask calcula a fila em uma leitura e devolve payloads binários v2.
O Node-RED inicia em dry-run e encaminha MQTT ao TTN quando habilitado. A chamada usa 120 segundos por padrão, definidos no Flask. O ESP32 recebe LoRaWAN
em classe C e controla display, LED e vibração. O Grafana consulta o PostgreSQL.

- [DEPLOYMENT.md](DEPLOYMENT.md) contém configuração Flask, Node-RED, MQTT, TTN e Grafana.
- [PROTOCOL.md](PROTOCOL.md) documenta a porta 10, os formatos binários e a migração v1.
- [BENCH_QUICKSTART.md](BENCH_QUICKSTART.md) guia a aula, da identificação da Flash ao teste ponta a ponta.
- [HARDWARE_ACCEPTANCE.md](HARDWARE_ACCEPTANCE.md) contém GPIO, diagnóstico e testes físicos.
- [FINAL_BENCH_READINESS_REPORT.md](FINAL_BENCH_READINESS_REPORT.md) registra builds, testes, simulação e pendências.
- [INTEGRATION_REPORT.md](INTEGRATION_REPORT.md) registra a integração de referência.
- [RELIABILITY_REPORT.md](RELIABILITY_REPORT.md) registra correções e validação de software.
- [MEMORY_BUDGET.md](MEMORY_BUDGET.md) reúne orçamento e comandos de medição.
- [INTEGRATION_READINESS.md](INTEGRATION_READINESS.md) centraliza os parâmetros e as confirmações pendentes.

## ESP32-S3 — servidor de configurações

A pasta `esp32/` contém um projeto independente do Flask, usando PlatformIO,
Arduino e Wokwi. O `platformio.ini` original das aulas está preservado na raiz.
O ambiente `meta3` mantém a plataforma pioarduino `55.03.30-2`, ESP32-S3,
compilação release, USB CDC e flash de 16 MB. O filtro compila os módulos na pasta `src/`. As versões das bibliotecas ficam no PlatformIO.

```text
esp32/
├── platformio.ini       configuração de compilação
├── partitions_8mb.csv  layout de 8 MiB
├── partitions_16mb.csv layout de 16 MiB
├── merge_firmware.py   combina bootloader, partições e aplicação
├── diagram.json        ESP32-S3 e simulação do botão e dos sinais de alerta
├── wokwi.toml          firmware e encaminhamento da porta HTTP
├── MIGRACAO_ESP32S3.md placa física: ambiente esp32s3, Wi-Fi real e testes
├── MODOS_WIFI_LORA.md  modos Wi-Fi/AP e LoRa, e-paper e contrato LoRa
├── include/wifi_secrets.example.h  modelo de credenciais (copiar para wifi_secrets.h)
└── src/main.cpp        máquina de estados, HTTP e integração dos módulos
```

Para a placa física, identifique a Flash com `python3 tools/detect_esp32.py` e
use `esp32s3_8mb` ou `esp32s3_16mb`. A capacidade e a porta são verificadas antes
da gravação. `esp32s3` continua como alias de 16 MiB. Siga o
[roteiro de bancada](BENCH_QUICKSTART.md) para gravar mediante autorização.

Gere o ZIP de um commit pelo comando `python3 tools/package_bench.py` em um clone
do Git. O ZIP contém fontes e `BENCH_COMMIT.txt`. Binários e credenciais ficam
fora do pacote de código.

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
  (BIGINT positivo), além de `establishment_name`, `qr_url` do Telegram e habilitação LoRaWAN. Retorna 400 se inválido, 500 se a NVS falhar
  ou redireciona para `/` após salvar.
- `GET /status`: estado do Wi-Fi, nome e ID atuais em texto simples. O cabeçalho
  `X-Uptime-Ms` informa o tempo desde o boot para conferir a reinicialização.
- `GET /resources`: uso de memória, maior bloco contíguo, stacks, flash e causa de reset.
- `POST /restart`: responde e agenda `ESP.restart()` após um segundo, sem apagar NVS.

Os valores padrão são `ESP32-01` e estabelecimento `1`. `Preferences` grava
os campos juntos na chave `config` do namespace `pager` na NVS.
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
