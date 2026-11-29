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

Confirme alimentação, GND comum e níveis da UART na revisão da placa. GPIO26–32 pertencem ao barramento de Flash/PSRAM e GPIO35–37 podem estar ocupados em módulos com memória octal. GPIO48 fica reservado à UART, embora a revisão 1.0 da DevKitC-1 ligue nele o LED integrado. Na revisão 1.1 o LED pode compartilhar GPIO38 e algumas variantes usam níveis de 1,8 V em GPIO47/48. Use conversão de nível quando a revisão exigir. Em LED endereçável alimentado a 5 V, confira se DIN aceita 3,3 V ou requer level shifter. [Revisões da Espressif](https://docs.espressif.com/projects/esp-faq/en/latest/hardware-related/development-board.html)

O GPIO4 fornece somente sinal para MOSFET lógico ou driver equivalente. Use resistor que mantenha o nível inativo mesmo durante o reset. Para acionamento ativo alto é pull-down, para ativo baixo é pull-up compatível com o circuito. No motor DC com escovas, dimensione alimentação, transistor e proteção a partir da corrente nominal e de partida. Use diodo de roda livre com cátodo ao positivo, GND comum, retorno de potência apropriado e desacoplamento próximo ao driver. Atuador LRA exige driver dedicado. Ligue a antena antes de alimentar o modem.

A build física começa com `PAGER_MOTOR_ENABLED=0`. Após inspecionar driver e confirmar a polaridade, habilite `PAGER_MOTOR_ENABLED=1` no ambiente de placa e ajuste `PAGER_MOTOR_ACTIVE_HIGH` para 0 ou 1. O perfil limita o RGB com `PAGER_LED_BRIGHTNESS` (48/255 por padrão). Não use GPIO48 para o RGB. A configuração Wi-Fi preserva a UART para identificação, com rádio desativado até confirmar o perfil no formulário.

No Wokwi, botão e NeoPixel constam do diagrama. O LED amarelo representa o sinal enviado ao driver do motor. O e-paper, o modem Radioenge, o circuito de potência e o rádio exigem aceitação física. [Componentes Wokwi](https://docs.wokwi.com/getting-started/supported-hardware)

## Gravação autorizada e diagnóstico

Siga a [detecção e gravação autorizada](BENCH_QUICKSTART.md). Os perfis físicos são `esp32s3_8mb` e `esp32s3_16mb`, com porta e capacidade verificadas pelo PlatformIO. Os comandos `status` e `mem` mostram estado, memória, Flash física e reset. `mem on` registra amostras a cada minuto e `mem off` encerra. `GET /resources` oferece o mesmo diagnóstico no Wi-Fi. Sem display, recupere o SoftAP mantendo o botão central pressionado e enviando `provision ap` por USB. Essa ação de provisionamento revela a senha temporária apenas no terminal local. `wifi` entra em configuração e `lora` volta à operação depois de salvar a configuração.

Em modo de configuração, pressione o botão central enquanto envia `diag on` pela serial. O diagnóstico dura 120 s e termina ao entrar em LoRa. Use `diag display`, `diag botao`, `diag motor` (1 s), `diag led` (azul por 1 s), `diag uart` (sonda AT e DevEUI sem join), `diag sync`, `diag tela 0` a `diag tela 6` e `diag off`. A ordem é sincronização, disponível, fila, chamada, cancelada, desatualizada e indisponível por conflito.

Para testar recepção sem rádio, envie `diag sync` e em até 45 s envie `RX:<hex>:10:-70:4`. Use o ID configurado, nonce 1 e CRC válido. Gere o payload na raiz do projeto, substituindo o estabelecimento 3 pelo ID configurado.

```bash
.venv/bin/python -c 'import time; from lora_protocol import encode_snapshot; print("RX:" + encode_snapshot(3,42,"waiting",2,7,6,int(time.time()),0,1).hex().upper() + ":10:-70:4")'
```

O teste serial confere decoder e tela sem saídas operacionais. Os comandos individuais exercitam motor e LED com prazo.

## Partições e regravação

Ambos os layouts mantêm NVS em `0x9000` (20 KiB), seleção OTA em `0xe000` (8 KiB) e início do aplicativo em `0x10000`. O de 8 MiB tem dois slots de 3.342.336 B e termina em `0x800000`. O de 16 MiB preserva os slots de 6.553.600 B da versão anterior e termina em `0x1000000`. A área de dados `spiffs` permanece reservada nos dois layouts. O firmware não monta filesystem no fluxo de execução e o projeto não possui servidor de atualização OTA.

Flash física diferente da imagem ou tabela que passa do limite pode impedir boot antes de qualquer diagnóstico. O preflight recusa capacidade diferente e o alvo `erase_upload` é bloqueado. Ele não identifica layouts conflitantes do mesmo tamanho instalados por outras aplicações. Em placa previamente provisionada, confirme o layout anterior e preserve a NVS antes de mudar uma tabela. Os layouts do Pager mantêm o endereço da NVS, mas mudam segundo slot, área de dados e metadados de seleção. Não conte com dados nessas áreas migrando automaticamente. Depois de uma gravação autorizada, confira partição em `mem` e persistência no formulário.

## Registro de aceitação física

Registre data, revisão da placa, commit, modem, perfil TTN, fonte, instrumentos e responsável. O estado inicial de todos os testes abaixo é **Pendente de teste físico**.

| Etapa | Pré-condição e dependências externas | Procedimento | Resultado esperado | Critério de aprovação | Resultado observado / estado |
|---|---|---|---|---|---|
| A. ESP32 isolado | Placa identificada e gravação autorizada | Grave o perfil físico indicado pelo detector. Teste boot, monitor Serial, `mem`, SoftAP, Station, configuração e reinício. Desligue Wi-Fi em teste controlado e restaure | Diagnóstico visível, NVS carrega os dados e SoftAP recupera acesso | Flash física suporta a tabela, parâmetros persistem, reset explicado e senha Station fora do log | — / Pendente |
| A. Variações de boot | Mesmo ESP32, periféricos desconectados, perfil de motor desabilitado | Inicie sem modem e display. Teste NVS vazia e credenciais Wi-Fi inválidas em unidade de teste | Wi-Fi/Serial oferecem configuração e o rádio fica desabilitado | Sem reinícios progressivos ou perda de diagnóstico | — / Pendente |
| B. E-paper e QR | Painel SSD1680, SPI e link oficial ou QR de teste explicitamente autorizado | Execute `diag display`, telas 0–6, atualizações parciais sucessivas e reinício. Desligue o display, repita e reconecte com alimentação desligada | Textos e QR legíveis, recuperação com BUSY normal, rádio e HTTP seguem acessíveis em falha | Confirme acentos, duas leituras do QR, sem ghosting impeditivo e sem travamento | — / Pendente |
| C. UART e rádio | Antena, modem, níveis elétricos, OTAA e perfil TTN confirmados | Com `diag uart`, confira AT e DevEUI. Habilite LoRaWAN e capture classe C, join, presença 14 B e snapshot 33 B em FPort 10 | O ID e a configuração coincidem no TTN. UART registra porta, tamanho e estado aceito | Join real, snapshot válido e rejeição de CRC, porta e sessão errados | — / Pendente |
| D. Botão, LED e motor | Driver inspecionado, polaridade configurada e fonte compatível | Teste primeiro LED e botão. Habilite motor e execute `diag motor` por 1 s. Chame e perca o enlace em seguida. Repita chamada e teste vencimento sem downlink final | Em espera, verde. Na chamada, vermelho e motor sincronizados a cada 500 ms. Em reset, configuração, falha, conflito e vencimento, saídas desligadas | Sem acionamento no boot. Corte até `served_at + prazo`. Botão por três segundos retorna à configuração | — / Pendente |
| E. Infraestrutura | PostgreSQL, Flask, Node-RED, MQTT/TTN e Grafana configurados pela equipe | Comece em dry-run. Confira payload e auditoria de ponta a ponta. Em rede autorizada, confira fila TTN, ative o modo escolhido e importe Grafana | Um destino por modem, logs localizam cada etapa, métricas por estabelecimento | Autorização de `replace` ou fila inspecionada para `push`. Grafana consistente com a fila e o período | — / Pendente |
| F. Escritores externos | Fluxo Telegram, responsável por reservas e URL do Telegram confirmados | Use dados de teste acordados para registrar uma reserva e chat externamente, associar modem, atender, cancelar e reutilizar. Force duplo vínculo só no banco isolado | Atualizações externas chegam ao pager. QR abre Telegram. Duplo vínculo mostra indisponibilidade com motor desligado | Código e chat preservados. Escritores gravam `served_at`. Cada pager recebe só seu estado | — / Pendente |
| G. Alimentação e reconexão | Osciloscópio e capacidade da fonte confirmados, circuito qualificado | Meça 3V3 e a fonte do motor durante Wi-Fi, TX, refresh, LED e partida do motor. Exercite rede, display e saídas em carga combinada numa bancada controlada | Sem brownout ou reset. Quando o firmware alterna para LoRa, o Wi-Fi é liberado. Para medir pico elétrico simultâneo, use carga de bancada independente em vez de mudar o firmware | Tensões dentro das especificações. Ausência de aquecimento indevido, glitches de motor ou causa de reset inesperada | — / Pendente |
| G. Estabilidade 24 h | Dois pagers, fonte, monitor e infraestrutura de ensaio ou emulação autorizada | Execute o roteiro abaixo com alternâncias, falhas e múltiplos destinos | Métricas estáveis e diagnóstico útil ao longo de todo o ensaio | Todas as metas de memória e resposta atendidas. Sem reset, vazamento, travamento ou associação cruzada | — / Pendente |

## Coleta por 24 horas

1. Salve o log USB a 115200 desde o boot e execute `mem on`. Marque hora, modo, atividade e quantidade de dispositivos. Use `mem` também antes/depois de cada troca de modo.
2. Alterne SoftAP, STA e LoRa periodicamente. Use entradas e chamadas autorizadas, cancelamento, reuso, falha de modem, indisponibilidade do backend e reset controlado. Após qualquer reset, registre a causa e retome `mem on`. Respeite o orçamento do rádio. Faça o tráfego intensivo adicional com testes locais.
3. Compare `interno_livre`, `interno_min`, `bloco_max`, PSRAM, stacks, reconexões, uplinks UART, RX aceitos/rejeitados, linhas UART inválidas e refresh/falhas de tela. Analise amostras do mesmo modo após reentrada. O mínimo desde o boot pode descer com o primeiro pico, sem indicar vazamento por si só.
4. Use 64 KiB internos livres como meta inicial no cenário de maior carga. Verifique margem de stack (meta de 1 KiB por tarefa de aplicação após aquecimento) e bloco contíguo compatível com alocações observadas. Investigue tendências persistentes de fragmentação ou quedas da memória. [Orçamento de memória](MEMORY_BUDGET.md)
5. Analise o log com `python3 tools/analyze_bench_log.py serial.txt`. Opcionalmente informe `--min-block` conforme o pico de alocação aceito. Anexe medição de corrente nominal, pico de partida e tensão mínima. Termine com `mem off` e registre o resultado de cada etapa. A aprovação exige hardware final e evidência do log.
