# Relatório de confiabilidade e prontidão de software

Este relatório registra a etapa anterior. A FBR acrescentou perfis de Flash,
pré-verificação de upload, exercícios no Wokwi e correção de POST em TCP
segmentado. Consulte [FINAL_BENCH_READINESS_REPORT.md](FINAL_BENCH_READINESS_REPORT.md)
para os resultados recentes.

## Escopo e baseline

O trabalho começou em `integration/pager-final`, no commit `8dc6d32`. `main` e `origin/main` estavam em `f767219`. A pasta local `.vscode/` e os ZIPs foram preservados. A baseline foi conferida antes da implementação com 18 testes Python no PostgreSQL descartável, suíte C++ e funções Node-RED. `esp32s3` e `meta3` compilaram. A baseline usava 52.072 B de RAM estática e 1.243.835 B (placa) ou 1.243.363 B (simulação) de Flash.

| Achado da auditoria | Correção ou limite |
|---|---|
| GxEPD2 fazia espera BUSY no mesmo loop da UART, com timeout de até 10 s por operação dessa biblioteca | O display ficou numa tarefa própria, com uma posição pendente e descarte de quadros intermediários. Continua usando atualização parcial/completa. BUSY alto antes de atualizar é sinalizado e o firmware tenta recuperar o painel com intervalo. GxEPD2 continua síncrona. Um display fisicamente travado pode conservar a última imagem, mesmo com LED e motor desligados |
| Alocações de QR e cópias de tela repetidas | QR v4 com buffers fixos, render evita reconstruir Strings para quadros idênticos e a fila de display é limitada. O desenho do relógio e a reutilização de fonte reduzem Flash |
| UART descartava apenas o prefixo de linhas longas e podia interpretar o sufixo como comando ou frame | Buffer fixo descarta a linha inteira. Há limite de bytes por iteração, tamanho verificado para AT+SENDB e apenas uma análise de RX |
| Diagnóstico podia entrar em JOIN no Wi-Fi e seguir sem confirmar classe após falha | Identificação UART em configuração conserva DevEUI sem JOIN. LoRaWAN requer consentimento local após conferir perfil. Driver exige classe C, lê novamente depois de configurá-la e repete detecção/backoff após falhas com comandos Radioenge conhecidos. [Manual Radioenge](https://www.radioenge.com.br/wp-content/uploads/2021/08/Manual_LoRaWAN.pdf) |
| Servidor Arduino alocava a partir de linhas e Content-Length antes dos handlers e podia aguardar pedido incompleto | Pré-validação de cabeçalho/corpo em TCP não bloqueante, com 2 s de prazo de entrada e formatos restritos. ACK e transmissão HTTP ainda dependem dos timeouts finitos da pilha Arduino e ficam no modo de configuração |
| Credenciais Station gravadas em duas chaves com janela de inconsistência | Nova gravação única de Wi-Fi, leitura das chaves antigas e limites de NVS. Provisionamento SoftAP preservado em tela e por comando local com botão. Diagnósticos comuns omitem senhas |
| Prazo fixo e risco de extensão após retransmissão | Backend usa 120 s por padrão e inclui prazo v2 sem aumentar o payload. Firmware usa hora oficial e margem de transporte, rejeita formato de chamada legado, conserva o prazo mínimo e pode desligar sem receber novo pacote |
| Duas associações diretas podiam resolver para a mais recente e mostrar dados do cliente errado | Snapshot detecta conflito no conjunto global, retorna indisponível e registra motivo no Node-RED. Escrita no Flask continua serializada. O banco e registros externos permanecem sob gestão dos respectivos serviços |
| `replace` era automático e a exclusividade não estava confirmada | Dry-run e broker desconectado são padrão. Modo real exige perfil medido e confirmação no fluxo. `replace` exige exclusividade e `push` aguarda evento terminal de no máximo um item próprio pendente |
| Reset, heap contíguo, falhas de display, reconexões e stack não eram visíveis | `mem`, `mem on` e `/resources`, com limites e contador de operação para bancada |
| Polaridade e circuito do motor eram pressupostos | Perfil físico mantém motor inativo até habilitação, polaridade e brilho configuráveis. Tarefa de saídas mantém prazo independente de BUSY. Watchdog e proteção de brownout continuam ativos |

O loop cede ao scheduler em 2 ms. A espera USB no boot tem limite de 2 s. Wi-Fi STA/SoftAP usa os estados e prazos existentes. O Radioenge tem prazos finitos para AT/UART/JOIN. As comparações de `millis()` usam diferença sem sinal. Validade e expiração de um estado ficam latched após vencer, para não reaparecer no próximo rollover. A tarefa adicional existe exclusivamente para isolar a espera síncrona do painel. A tarefa original de saídas continua sendo a única que escreve durante a operação. O armazenamento do display é acessado por sua tarefa, com amostras dos estados em mailbox limitada. A falha de alocar a tarefa de display degrada somente a visualização.

## Validação executada

- Python com PostgreSQL 16 descartável em loopback. **20 aprovados, zero falhas.** Testes incluem precisão do v2, janelas de 120/300 s, timeout oficial, alterações externas, concorrência, cancelamento, ausência de horário, conflitos, Grafana e replay Flask → Node-RED → firmware nativo. O teste SQL de estresse criou 480 entradas, fez 240 alterações de grupo e centenas de transições de estado, chegando a mais de 1.200 alterações no fixture.
- C++ com `-Wall -Wextra -Werror`. Protocolo, janela, duplicação, sessão e rollover, parser HTTP e descarte UART passaram. O stress reusou 400 entradas em **1.200 transições** e rejeitou outras **1.200 duplicatas**. O novo driver foi executado com UART e relógio locais simulados, incluindo modem ausente, configuração sem transmissão, confirmação de classe C, join, RX, timeout e recuperação.
- Node.js validou as funções do JSON, erro do backend, broker offline, deduplicação, limites, bloqueio de replace sem confirmação e confirmação de push. Node-RED **4.1.18** carregou o fluxo em loopback e gerou um downlink candidato via Flask e PostgreSQL reais de teste em dry-run. A instância de teste ficou sem broker.
- `esp32s3` e `meta3` **COMPILADOS** com o ambiente existente. Consulte [MEMORY_BUDGET.md](MEMORY_BUDGET.md) para tamanhos, margem, análise ELF e avisos. Nenhuma dependência de produção foi adicionada.
- O PostgreSQL oficial, seus dados e o schema foram deixados como na referência. A proteção de conflitos e os testes usaram fixtures descartáveis. As mudanças do Telegram e as reservas foram simuladas por um escritor direto em SQL. A autoria e a semântica do código de reserva continuam com a equipe.

## Estado e limitações

| Componente | Classificação | Evidência ou pendência |
|---|---|---|
| Flask, snapshots, v2 e concorrência | IMPLEMENTADO · TESTADO POR SOFTWARE | SQL isolado, testes de estresse e replay |
| Sessão, saídas e driver ESP32 | IMPLEMENTADO · TESTADO POR SOFTWARE · COMPILADO | Teste lógico e UART simulada. Faltam sinal real, alimentação e rádio do laboratório conforme o perfil LoRaWAN |
| Wi-Fi, NVS, HTTP, e-paper, QR, LED e motor | IMPLEMENTADO · COMPILADO · PENDENTE DE TESTE FÍSICO | Limites e configuração validados por código, HTTP pré-parser nativo. NVS corrompida, transição em placa, BUSY real, fonte e 24 h ainda precisam de bancada |
| Node-RED | IMPLEMENTADO · TESTADO POR SOFTWARE · PENDENTE DE CONFIGURAÇÃO | Dry-run desconectado e políticas simuladas. Credenciais, permissão da fila e eventos reais pendentes |
| TTN/MQTT/LoRaWAN | PENDENTE DE CONFIGURAÇÃO · PENDENTE DE INTEGRAÇÃO EXTERNA | Confirmar região, RX2, DR de uplink, classe, IDs, estratégia e causa da falha relatada |
| Grafana | TESTADO POR SOFTWARE · PENDENTE DE CONFIGURAÇÃO | Consultas PostgreSQL passam. Instância e carregamento do dashboard reais pendentes |
| Reservas e Telegram | TESTADO POR SOFTWARE · PENDENTE DE INTEGRAÇÃO EXTERNA | Fixture direto em SQL provou preservação. Fluxo definitivo, link e contrato dependem da equipe |
| Wokwi e 24 h físicos | COMPILADO (meta3) · PENDENTE DE TESTE FÍSICO | Artefato combinado existe. Simulação gráfica e ensaio de bancada não foram executados nesta etapa |

O perfil elétrico, a alimentação, a revisão do ESP32 e a disponibilidade de SRAM em execução são os principais riscos físicos. O checklist incremental e a coleta de 24 h estão em [HARDWARE_ACCEPTANCE.md](HARDWARE_ACCEPTANCE.md). A matriz de dependências e como preenchê-las está em [INTEGRATION_READINESS.md](INTEGRATION_READINESS.md).

## Arquivos

**Novos:** `.env.example`, `pager_settings.py`, `esp32/src/{bounded_web_server.h,line_buffer.h,pager_http.h}`, `esp32/test/{native/Arduino.h,test_lora_modem.cpp}`, `INTEGRATION_READINESS.md`, `MEMORY_BUDGET.md` e `RELIABILITY_REPORT.md`.

**Atualizados:** Flask, consulta SQL operacional, codec Python, driver e firmware ESP32, perfil de build/GPIO, tela e saídas, sessão/protocolo, fluxo Node-RED, fixtures/testes e documentação pontual. A relação completa pode ser consultada com `git diff --name-status 8dc6d32 HEAD`. O trabalho fica na branch local `integration/pager-final`.
