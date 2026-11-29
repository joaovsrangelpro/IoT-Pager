# IoT Pager — modos Wi-Fi/AP e LoRa com e-paper

Este documento descreve como o firmware do ESP32-S3 alterna entre a
configuração por Wi-Fi e a operação da fila por LoRaWAN, com as telas no
e-paper. Cobre também a integração com o backend Flask.

## 1. Hardware e ligações

Os pinos seguem o kit e o material da disciplina ENG4051 (Teoria02,
Teoria07, Resumo07 e Pratica02). Nenhum pino foi escolhido sem fonte.

| Periférico | Sinal | GPIO do ESP32-S3 | Fonte |
|---|---|---|---|
| E-paper WeAct 2,9" P&B (SSD1680, `GxEPD2_290_T94_V2`) | VCC / GND | 3V3 / GND | Teoria02 |
| | SDA (MOSI) | 11 | Teoria02 |
| | SCL (SCK) | 12 | Teoria02 |
| | CS | 10 | Teoria02 |
| | D/C | 14 | Teoria02 |
| | RES | 15 | Teoria02 |
| | BUSY | 16 | Teoria02 |
| Modem LoRaWAN Radioenge (AT, 9600 baud) | TX do modem → RX do ESP32 | 47 | Teoria07 (`Serial1.begin(9600, SERIAL_8N1, 47, 48)`) |
| | RX do modem ← TX do ESP32 | 48 | Teoria07 |
| Joystick digital (ativo em nível baixo) | Botão central | 5 | Pratica02 ("botão central (pino 5)") |

O LoRa usa UART e o e-paper usa SPI, então os dois não compartilham
barramento. O SPI do e-paper usa os pinos padrão do ESP32-S3 (SCK 12,
MOSI 11), como no código das aulas.

**Estado da placa nos testes (2026-11-18):** só o ESP32-S3 estava conectado.
Uma sondagem confirmou isso:

- **Modem:** não respondeu a `AT` em nenhuma combinação (pinos 47/48 ou
  48/47, a 9600 ou 115200 baud).
- **Pinos 16, 47 e 48:** apenas acompanharam o pull-up ou pull-down interno,
  ou seja, nada estava acionando essas linhas.

Por isso, a recepção LoRa real e o desenho no e-paper ainda **não foram
validados fisicamente** (veja a seção 9).

## 2. Máquina de estados

```text
            boot
              │  modo salvo = LoRa, configuração completa
              │  e botão central solto?
     ┌────────┴─────────┐
    não                 sim
     ▼                   ▼
 WIFI_CONFIG ──STA ok──▶ WIFI_CONNECTED          LORA_OPERATION
 (SoftAP se STA falha)  ◀─queda > 30 s─           (Wi-Fi desligado)
     │                     │                          │   ▲
     └──── POST /mode/lora (exige configuração) ─────▶│   │ nova tentativa
                                                      ▼   │ (60 s, 120 s, … 10 min)
     ◀──── botão central 3 s / comando "wifi" ───── ERROR ─┘
     ◀──── botão central 3 s / comando "wifi" ───── LORA_OPERATION
```

- **WIFI_CONFIG**
  - Tenta a rede do estabelecimento. As credenciais salvas pela página têm
    prioridade; na falta delas, usa `include/wifi_secrets.h`.
  - Se não conectar em 20 s, ou se não houver rede configurada, abre o
    SoftAP `Pager-XXXX`.
  - A senha do SoftAP tem 8 dígitos, é gerada uma única vez por placa e fica
    salva na NVS. Ela aparece no e-paper e na serial.
  - O pager continua tentando a rede em segundo plano.
- **WIFI_CONNECTED**
  - Mostra a rede, o IP e o estado no e-paper, e sincroniza o horário por NTP
    (UTC−3).
  - O SoftAP é fechado 2 min depois da conexão.
  - O modem LoRa também é iniciado nesse modo. Assim a página mostra o DevEUI
    e o modem já tenta o JOIN antes da troca de modo.
- **LORA_OPERATION**
  - Desliga o Wi-Fi e o servidor HTTP.
  - Recebe downlinks na classe C e envia um uplink de presença ao conectar,
    depois outro a cada 15 min.
  - Mostra a fila no e-paper.
- **ERROR**
  - Mostra o erro na tela e na serial e tenta de novo sem reiniciar a placa.
    A espera entre tentativas dobra até 10 min.
  - O pager nunca chama `ESP.restart()` sozinho.

Persistência na NVS, namespace `pager`:

| Chave | Conteúdo |
|---|---|
| `config` | Nome e estabelecimento, no mesmo formato de antes. |
| `mode` | 0 = Wi-Fi, 1 = LoRa. |
| `wifi_ssid`, `wifi_pass` | Rede salva pela página. |
| `ap_pass` | Senha do SoftAP. |
| `queue` | Última atualização da fila aceita. |

Configuração incompleta, ou seja, sem `config` gravado, sempre leva ao modo
Wi-Fi. A página recusa ativar o LoRa com HTTP 409 nesse caso.

**Proteção contra reinícios em sequência:** se a placa reiniciar 3 vezes
seguidas por falha (panic, watchdog ou brownout), entra no modo Wi-Fi. O
contador zera depois de 60 s estáveis.

## 3. Como alternar entre os modos

| De → para | Como |
|---|---|
| Wi-Fi → LoRa | Botão **"Finalizar configuração e ativar modo LoRa"** na página (`POST /mode/lora`), ou comando `lora` na serial |
| LoRa/ERROR → Wi-Fi | **Segurar o botão central do joystick (GPIO5) por 3 s**, ou comando `wifi` na serial USB (115200) |
| Qualquer → Wi-Fi no boot | Ligar a placa com o botão central pressionado |

Sem o joystick, a recuperação é pela serial USB com o comando `wifi`.

## 4. Rotas HTTP do pager

As rotas existentes foram mantidas: `GET /`, `POST /config`, `GET /status` e
`POST /restart`. As três primeiras linhas de `/status` têm o mesmo formato; as
linhas novas vêm depois delas.

| Rota | Função |
|---|---|
| `GET /` | Formulário anterior, mais as seções de Wi-Fi e modem LoRa (estado e DevEUI) e o botão para ativar o LoRa. |
| `POST /wifi` | `ssid` (1–32 bytes) e `password` (vazia ou 8–63 caracteres). Responde 400, 500 ou 303. Salva na NVS e reconecta, mantendo o SoftAP aberto. |
| `POST /mode/lora` | Responde 409 se a configuração estiver pendente. Caso contrário, responde 200 e troca de modo após 1 s. |
| `GET /status` | Agora inclui também modo, configuração, rede, IP, SoftAP, estado do LoRa e DevEUI. |

## 5. Contrato LoRa (versão 1)

Não existia protocolo LoRa no projeto. O contrato abaixo está implementado
em `esp32/src/pager_protocol.cpp` e `lora_protocol.py`, e os dois lados são
testados com os mesmos vetores.

### Identificação

O banco já usava `iot_pager_queue_entry.lora_modem_id = '44098'`, que é o ID
na **etiqueta do modem** e corresponde ao `device_id` do TTN da prática 07.
Essa convenção foi mantida.

O backend envia cada downlink para `v3/<app>/devices/<lora_modem_id>/down/push`.
O LoRaWAN só entrega a mensagem àquele modem, cifrada com as chaves de sessão
dele. Na aplicação, o pager confere tipo, tamanho, CRC, status e estabelecimento.

### Downlink: atualização da fila

Porta 10, 13 bytes, big-endian.

| Bytes | Campo |
|---|---|
| 0 | `0x01` |
| 1–4 | `establishment_id` |
| 5–8 | `iot_pager_queue_entry.id` |
| 9–10 | Posição (1 = próximo; 0 quando não está aguardando) |
| 11 | Status, na ordem do enum do PostgreSQL: 0 `waiting`, 1 `served`, 2 `cancelled` |
| 12 | CRC-8/SMBUS (polinômio 0x07, inicial 0) dos bytes 0–11 |

Exemplo: estabelecimento 3, entrada 42, posição 5, `waiting` →
`01000000030000002A0005007B`.

O modem entrega esse payload como `RX:01000000030000002A0005007B:<porta>:<rssi>:<snr>`.

### Uplink: presença

Porta 10, 11 bytes.

| Bytes | Campo |
|---|---|
| 0 | `0x81` |
| 1–4 | `establishment_id` |
| 5–8 | Último `entry_id` recebido |
| 9 | Motivo: 0 entrada no modo LoRa, 1 sinal de vida |
| 10 | CRC-8 |

O gateway pode usar esse uplink para reenviar o estado atual ao pager.
`lora_protocol.decode_hello()` faz a decodificação.

### Comportamento no pager

| Mensagem | Resultado |
|---|---|
| Válida | Atualiza a tela e é salva na NVS. |
| Inválida (tamanho, tipo, CRC, status ou outro estabelecimento) | Ignorada e registrada na serial com o motivo. A tela não muda. |

Mensagens de texto enviadas a todos os dispositivos, como o alerta da
prática 07, são ignoradas porque têm tamanho inválido.

### Configuração do modem

Ao iniciar, o pager executa esta sequência de comandos AT:

1. `AT`
2. `AT+DEUI=?`
3. `AT+CLASS=?`; se a classe não for C, envia `AT+CLASS=C` uma vez.
4. `AT+NJS=?`
5. `AT+JOIN`, se ainda não estiver conectado. Em caso de falha, tenta de
   novo após 30 s, 60 s e assim por diante, até 10 min.

A classe C é necessária porque, na classe A, o pager só receberia algo logo
depois de transmitir. **O dispositivo também precisa estar configurado como
classe C no console do TTN.**

## 6. Backend (Flask)

### Cadastro na fila

O formulário ganhou o campo opcional **"Pager (ID na etiqueta do modem
LoRa)"**.

- **Validação:** o valor segue as regras de ID do TTN e é convertido para
  minúsculas.
- **Uso único:** o mesmo pager não pode estar em duas entradas aguardando ao
  mesmo tempo. Isso é verificado pela aplicação e pelo novo índice
  `iot_pager_queue_entry_one_waiting_per_modem` em `schema.sql`.
- **Atenção:** o índice só passa a existir no banco depois de rodar
  `python db.py`. Esse comando não foi executado nesta sessão.

A página da fila mostra o pager de cada entrada.

### Rota `GET /establishments/<id>/lora/downlinks`

A rota devolve, em JSON, o estado atual de cada pager do estabelecimento:
`entry_id`, `lora_modem_id`, `status`, `position`, `payload_hex`, `topic` e
`body`, este último pronto para o TTN.

- **Entrada considerada:** para cada pager, vale só a entrada mais recente
  dele, em qualquer estabelecimento. Assim, um pager reaproveitado não recebe
  o estado do cliente anterior.
- **Posição:** usa a mesma ordenação da página da fila (`joined_at`, `id`).
- **Banco:** o ESP32 nunca consulta o PostgreSQL.

### Gateway (dependência externa, não implementada aqui)

O projeto não tem um gateway que publique no MQTT do TTN. Seguindo a
arquitetura da prática 07, o fluxo esperado no Node-RED é:

1. Depois de uma ação na fila (cadastrar, dar baixa ou cancelar), ou
   periodicamente, chamar `GET /establishments/<id>/lora/downlinks`.
2. Usar `split` em `downlinks` e um `change` para `msg.topic = item.topic` e
   `msg.payload = item.body`.
3. Publicar com o nó `mqtt out` no broker do TTN (aplicativo `iot`).
4. Opcional: assinar `v3/iot/devices/+/up`, decodificar o uplink de presença e
   republicar o estado do pager.

O aplicativo do TTN pode ser trocado pela variável `TTN_APP_ID`, cujo padrão
é `iot`.

## 7. Telas do e-paper

A tela é de 296×128 pixels, com `setRotation(3)` e fontes U8g2 Helvetica,
como nas aulas.

- **Tela Wi-Fi:** nome, estabelecimento, modo (Wi-Fi ou AP do pager), rede,
  senha do SoftAP (só no modo AP), IP, status da conexão, estado da
  configuração e instrução para ativar o LoRa.
- **Tela LoRa:**
  - posição em destaque (fonte `logisoso50`, com dois dígitos), estado do
    atendimento, estabelecimento, enlace LoRa (`CONECTADO`,
    `RECEBENDO -70 dBm`, `SEM REDE` ou `SEM MODEM`) e horário da última
    atualização;
  - quando o status é `served`, mostra o aviso invertido **SUA VEZ!**; quando
    é `cancelled`, mostra **CANCELADO**;
  - sem horário sincronizado, mostra "há N min".
- **Tela de erro:** título, detalhe e instrução de recuperação.

Política de atualização:

- O conteúdo é montado 4 vezes por segundo, mas a tela só é redesenhada se ele
  mudar.
- A atualização é parcial. Ela passa a ser completa na troca de tela e a cada
  10 parciais, para evitar fantasmas.
- O "há N min" muda de minuto em minuto até 10 min e depois de 5 em 5 min.
- Um pull-down no BUSY impede que a ausência da tela trave o firmware. Uma
  atualização completa com menos de 300 ms é registrada como "tela não
  detectada".

## 8. Comandos pela serial USB (115200)

| Comando | Ação |
|---|---|
| `status` | Modo, rede, LoRa, DevEUI e fila. |
| `wifi` | Volta ao modo de configuração. |
| `lora` | Entra no modo LoRa (exige configuração completa). |
| `limpar` | Apaga a fila salva, por exemplo ao reaproveitar o pager. |
| `RX:<hex>:<porta>:<rssi>:<snr>` | **Teste:** injeta uma linha como se tivesse vindo do modem. É marcada na serial como simulação. |

## 9. Testes

### Na placa física (ESP32-S3, sem periféricos, rede `LabIoT`)

- **Sondagem do hardware:** modem e e-paper ausentes (seção 1).
- **Boot:**
  - modo Wi-Fi, conexão na `LabIoT` e IP impresso;
  - modem marcado como ausente após 3 tentativas, sem travar o modo Wi-Fi;
  - e-paper ausente detectado em cerca de 80 ms por atualização, sem bloqueio.
- **HTTP:**
  - `GET /` com as novas seções;
  - `/status` com as linhas antigas e as novas;
  - `POST /wifi` com SSID vazio, SSID de 33 bytes e senha curta: 400;
  - `POST /config` inválido: 400, como antes.
- **Wi-Fi → LoRa pela página:** `POST /mode/lora` respondeu 200, o Wi-Fi
  foi desligado (ping sem resposta), o modem foi dado como ausente e o pager
  entrou em ERROR. A nova tentativa automática ocorreu após 60 s.
- **Downlinks injetados pela serial (simulação, não vieram do rádio):**
  - mensagem válida: aceita, com posição 3 e depois 1;
  - outro estabelecimento: rejeitada;
  - CRC alterado: rejeitada;
  - texto `RX:4a616e…`, hex inválido e campos vazios: rejeitados.
- **Persistência:** depois de reiniciar, o pager voltou direto ao modo LoRa
  e restaurou a fila. Havia um erro de fuso no horário restaurado (18:33 em
  vez de 15:33), que foi corrigido e confirmado.
- **LoRa → Wi-Fi pelo comando `wifi`:** havia um defeito em que o SoftAP abria
  na hora, por estouro de `millis()` sem sinal. Depois da correção, o pager
  reconectou em 1,2 s.
- **SoftAP:** a abertura foi observada na serial (`Pager-4CBC`,
  `192.168.4.1`), mas nenhum cliente foi conectado a ele.
- **`POST /restart`:** reiniciou a placa e manteve o modo Wi-Fi e a
  configuração.

### Automatizados no computador

- `c++ … test/test_pager_protocol.cpp` (com AddressSanitizer e UBSan):
  parser `RX:`, CRC, decodificação, rejeições e uplink.
- `python -m unittest discover -s tests`: 9 testes.
  - Protocolo, com os mesmos vetores do firmware.
  - Rota de downlinks com banco simulado.
- `pio run -e esp32s3` e `pio run -e meta3`: compilam sem avisos nos fontes
  do projeto.

### Contra o PostgreSQL real (somente leitura)

- **Consulta de downlinks:** executada em transação somente leitura.
- **Rota pelo Flask:** para o estabelecimento 17, gerou o downlink do pager
  `44098` (entrada 213, posição 4).
- **Validação do formulário:** IDs de modem inválidos foram recusados, sem
  inserir linhas (206 antes e depois).

### Pendentes (dependem de hardware ou infraestrutura)

- Recepção LoRa real: modem conectado, JOIN no TTN, classe C no console e um
  gateway publicando `down/push`.
- Desenho real no e-paper: layout, legibilidade e fantasmas.
- Botão central: pressão longa de 3 s e boot com o botão pressionado.
- Configuração completa pelo SoftAP com um celular.
- Aplicar o índice novo com `python db.py`.
- Simulação no Wokwi: o ambiente `meta3` compila, mas não foi executado. O
  `diagram.json` não tem e-paper nem modem.

## 10. Limitações

- **Bloqueio na atualização completa:** a atualização completa do e-paper
  leva cerca de 2 s com a tela real (espera do BUSY no GxEPD2). Nesse
  intervalo o servidor HTTP não atende. Isso só acontece na troca de tela e
  a cada 10 atualizações.
- **IDs de 32 bits:** IDs de entrada ou estabelecimento acima de 32 bits não
  cabem no payload. A rota os lista em `errors` em vez de truncar.
- **Horário após reiniciar no modo LoRa:** como não há NTP nesse modo, o
  horário só fica disponível depois de passar pelo modo Wi-Fi. Até lá a tela
  mostra o tempo decorrido.
- **`served_at`:** o `app.py` não preenche essa coluna ao dar baixa. Isso já
  acontecia antes e não foi alterado.
