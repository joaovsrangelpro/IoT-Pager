# IoT Pager — modos Wi-Fi/AP e LoRa com e-paper

Este documento descreve como o firmware do ESP32-S3 alterna entre a
configuração por Wi-Fi e a operação da fila por LoRaWAN, com as telas no
e-paper. Cobre também a integração com o backend Flask.

## 1. Hardware e ligações

Os GPIOs ficam em `src/pager_pins.h`. A tabela abaixo complementa a [aceitação física](../HARDWARE_ACCEPTANCE.md).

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
| Joystick digital (ativo em nível baixo) | Botão central | 5 | Pratica02 |
| Motor | Comando do driver | 4 | Firmware A3 do colega |
| LED RGB externo | DIN | 38 | Firmware A3 do colega |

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
validados fisicamente** na integração A3.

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
  - O modem é sondado pela UART para mostrar o DevEUI. JOIN e uplink só são solicitados após habilitar a operação LoRaWAN.
- **LORA_OPERATION**
  - Desliga o Wi-Fi e o servidor HTTP.
  - Recebe downlinks na classe C e envia um uplink de presença ao conectar,
    depois outro a cada 15 min por padrão. Cada presença abre uma sincronização com nonce.
  - Mostra a fila no e-paper.
- **ERROR**
  - Mostra o erro na tela e na serial e tenta de novo sem reiniciar a placa.
    A espera entre tentativas dobra até 10 min.
  - O pager nunca chama `ESP.restart()` sozinho.

Persistência na NVS, namespace `pager`:

| Chave | Conteúdo |
|---|---|
| `config` | ID, nome, local, link do Telegram e opção LoRaWAN. Aceita campos antigos, com LoRaWAN inicialmente desabilitado. |
| `mode` | 0 = Wi-Fi, 1 = LoRa. |
| `wifi` | Rede gravada em uma chave. As chaves anteriores continuam sendo lidas na migração. |
| `ap_pass` | Senha do SoftAP. |
| `queue` | Chave legada. A operação A3 começa uma sessão nova e ignora esse cache. |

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

## 5. Rádio, telas e diagnóstico

O Radioenge opera a 9600 baud. O driver usa `AT`, `AT+DEUI=?`,
`AT+CLASS=?`, `AT+CLASS=C`, `AT+NJS=?`, `AT+JOIN` e `AT+SENDB`.
Uma falha na UART reinicia a sondagem. As credenciais OTAA e a região
são provisionadas no modem e no TTN. Consulte o [protocolo v2](../PROTOCOL.md)
para payload, ordenação, compatibilidade e expiração.

O módulo `tela` possui uma instância do SSD1680 com fontes U8g2,
atualização parcial e completa periódica em tarefa isolada com mailbox de uma posição. BUSY preso é observado, com tentativa limitada de recuperação. O desenho muda por estado, relógio e campos visíveis.
A tela de fila usa o layout do colega, com posição em destaque,
contagem de grupos e estimativa. O QR aparece quando há link HTTPS configurado.

A configuração preserva a NVS antiga. A operação aguarda sincronização e
distingue disponível, fila, chamada, cancelamento e dados desatualizados.
O LED verde indica fila. Na chamada, LED vermelho e motor pulsam juntos.
As saídas em tarefa separada respeitam o prazo mesmo durante a atualização do e-paper.

Na serial USB a 115200, use `status`, `wifi` e `lora`. Em configuração,
`limpar` remove o cache v1. Diagnóstico físico habilitado pelo botão
permite testar display, botão, motor, LED, UART e recepção por Serial.
Veja comandos, ligações e checklist em [HARDWARE_ACCEPTANCE.md](../HARDWARE_ACCEPTANCE.md).
