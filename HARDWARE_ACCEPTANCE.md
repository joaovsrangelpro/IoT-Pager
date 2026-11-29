# Aceitação física do IoT Pager

Use ESP32-S3 DevKitC-1, cabo USB de dados, e-paper WeAct P&B 2,9″ (296 × 128, SSD1680, `GxEPD2_290_T94_V2`), modem LoRaWAN Radioenge e antena, botão central, motor de vibração com driver e LED RGB endereçável compatível com `rgbLedWrite()`.

## Ligações e alimentação

| Módulo | Sinal no ESP32-S3 | GPIO |
|---|---|---:|
| E-paper | MOSI/SDA | 11 |
| E-paper | SCK/SCL | 12 |
| E-paper | CS | 10 |
| E-paper | DC | 14 |
| E-paper | RST | 15 |
| E-paper | BUSY | 16 |
| Radioenge | RX do ESP32, ligado ao TX do modem | 47 |
| Radioenge | TX do ESP32, ligado ao RX do modem | 48 |
| Botão | Contato a GND, pull-up interno | 5 |
| Motor | Sinal para o circuito de acionamento | 4 |
| LED RGB externo | DIN | 38 |

Confirme alimentação, GND comum e níveis da UART na revisão da placa. GPIO48 fica reservado à UART, embora a revisão 1.0 da DevKitC-1 ligue nele o LED integrado. Na revisão 1.1 o LED pode compartilhar GPIO38 e algumas variantes usam níveis de 1,8 V em GPIO47/48. Use conversão de nível quando a revisão exigir. Em LED endereçável alimentado a 5 V, confira se DIN aceita 3,3 V ou requer level shifter. [Revisões da Espressif](https://docs.espressif.com/projects/esp-faq/en/latest/hardware-related/development-board.html)

Para motor DC com escovas, ligue GPIO4 ao gate de um MOSFET de nível lógico ou a um driver equivalente. Use pull-down para garantir desligamento durante o reset, fonte dimensionada pela corrente de partida e diodo de roda livre em paralelo com o motor, com cátodo no positivo. Para atuador LRA, use driver apropriado. O GPIO4 fornece somente o sinal de comando. Ligue a antena antes de alimentar o modem.

No Wokwi, botão e NeoPixel constam do diagrama. O LED amarelo representa o sinal enviado ao driver do motor. O e-paper, o modem Radioenge, o circuito de potência e o rádio exigem aceitação física. [Componentes Wokwi](https://docs.wokwi.com/getting-started/supported-hardware)

## Gravação autorizada e diagnóstico

Em `esp32/`, compile com `pio run -e esp32s3` e identifique a porta por `pio device list`. Quando autorizado, grave com `pio run -e esp32s3 -t upload --upload-port <porta>` e abra `pio device monitor -e esp32s3` a 115200 baud. O comando `status` mostra o modo e o estado atual. `wifi` entra em configuração e `lora` volta à operação depois de salvar a configuração.

Em modo de configuração, pressione o botão central enquanto envia `diag on` pela serial. O diagnóstico dura 120 s e termina ao entrar em LoRa. Use `diag display`, `diag botao`, `diag motor` (1 s), `diag led` (azul por 1 s), `diag uart` (sonda AT, DevEUI, classe e join), `diag sync`, `diag tela 0` a `diag tela 5` e `diag off`. As seis telas em ordem são sincronização, disponível, fila, chamada, cancelada e desatualizada.

Para testar recepção sem rádio, envie `diag sync` e em até 45 s envie `RX:<hex>:10:-70:4`. Use o ID configurado, nonce 1 e CRC válido. Gere o payload na raiz do projeto, substituindo o estabelecimento 3 pelo ID configurado.

```bash
.venv/bin/python -c 'import time; from lora_protocol import encode_snapshot; print("RX:" + encode_snapshot(3,42,"waiting",2,7,6,int(time.time()),0,1).hex().upper() + ":10:-70:4")'
```

O teste serial confere decoder e tela sem saídas operacionais. Os comandos individuais exercitam motor e LED com prazo.

## Registro de aceitação física

Registre data, revisão da placa, commit, modem, ambiente TTN e responsável. Preencha a coluna **Observado** durante o teste.

| Teste | Pré-condição | Procedimento | Resultado esperado e critério de aprovação | Observado |
|---|---|---|---|---|
| Alimentação | Pinagem, nível lógico, driver e antena conferidos | Inspecione, ligue e reinicie | Sem reset por queda de tensão, motor desligado no boot | — |
| Gravação e boot | Binário `esp32s3`, porta e autorização disponíveis | Grave e observe boot na serial | Serial a 115200 e sem ciclo de reinícios | — |
| E-paper e botão | Display e botão ligados | Execute `diag display`, `diag botao`, `diag tela 0..5` | BUSY observado, acentos legíveis, layouts sem sobreposição, botão muda de nível | — |
| LED e motor | Driver ligado e diagnóstico habilitado | Execute `diag motor` e `diag led` separadamente | Vibração e azul por cerca de 1 s, com desligamento automático | — |
| UART, modem e join | DevEUI, OTAA, plano e classe C configurados | Use `diag uart`. Entre em LoRa e observe eventos no TTN | DevEUI confere. TTN registra presença v2 e downlink FPort 10 | — |
| Wi-Fi, SoftAP e NVS | Placa com botão e navegador | Abra em SoftAP e Station. Salve os campos, reinicie e alterne modos | Valores persistem. Senha Station fica fora da tela. Botão por 3 s desliga alertas e abre configuração | — |
| Node-RED e Grafana | Infraestrutura configurada | Importe, confira MQTT e execute a consulta manual. Filtre no Grafana | Destino TTN correto e métricas coerentes com o local e o período | — |
| Disponível e avanço | Pager sincronizado e dois grupos de teste | Associe o pager ao segundo. Atenda o primeiro | Posição 2 vira 1. LED verde e motor desligado | — |
| QR | Link oficial configurado | Escaneie com dois celulares | Ambos leem o endereço correto | — |
| Chamada e expiração | Pager aguardando atendimento | Faça a baixa. Anote `served_at`. Repita o snapshot e bloqueie o downlink de expiração | Motor e vermelho pulsam a cada 500 ms. Param até 5 min após a baixa. Histórico permanece `served` | — |
| Reinício durante chamada | Chamada em curso | Reinicie com o rádio temporariamente sem downlinks | Sem alerta até snapshot da sessão nova. A expiração original prevalece | — |
| Cancelamento e reuso | Pager na fila e outro cliente de teste | Cancele, associe a nova entrada e reapresente um snapshot anterior | Cancelamento breve sem alerta. Nova entrada domina e o snapshot antigo é rejeitado | — |
| Perda do enlace | Pager sincronizado | Interrompa modem ou backend e restabeleça | Falha detectada ou prazo excedido desliga saídas e sinaliza dados antigos. Nova presença recupera | — |
| Múltiplos pagers, reservas e Telegram | Dois pagers, dois locais e serviços da equipe disponíveis | Faça cadastro externo, edite e atenda no Flask | Cada pager recebe seu estado. Reserva e chat permanecem intactos. Serviços externos observam a mudança | — |
