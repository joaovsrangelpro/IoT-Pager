# Relatório final de preparação de bancada

## Baseline e auditoria

A etapa começou em `integration/pager-final` no commit `c2dd251`. `main` e `origin/main` apontavam para `f767219`. Os 20 testes Python com PostgreSQL descartável, as suítes C++ (protocolo, sessão, HTTP e modem) e JavaScript (Node-RED) passaram antes das mudanças. A baseline recompilou `esp32s3` e `meta3` com 52.560 B de RAM estática e 1.229.943 B/1.229.491 B de Flash respectivamente.

O perfil físico anterior publicava uma imagem de 16 MiB sobre o manifesto genérico N8. A revisão binária de chamada já tinha um discriminador inequívoco, por isso foi preservada. A auditoria também identificou risco de exibir uma chamada vencida ao recuperar o e-paper a partir do quadro em espera. Finalmente, o Wokwi reproduziu um panic no Arduino WebServer. Um GET apagava a lista de cabeçalhos e o POST seguinte disparava uma asserção em `WebServer::_collectHeader`.

## Alterações e evidência

| Componente | Antes | Alteração e evidência | Estado final | Pendência |
|---|---|---|---|---|
| Flash 8/16 MiB | Um perfil físico de 16 MiB | Dois perfis compartilhando fonte, GPIO e bibliotecas. CSVs alinhados e dentro da capacidade. esptool 5.0.2 confirmou cabeçalhos de 8/16 MiB em artefatos locais | IMPLEMENTADO · COMPILADO · TESTADO POR SOFTWARE | Identificar a capacidade física das unidades antes da gravação |
| Preflight | Sem identificação real antes de gravar | `flash-id` com porta serial explícita e tamanho exato. Teste de tamanho divergente com fixture e teste real do alvo PlatformIO com porta fictícia bloqueada antes de escrever | IMPLEMENTADO · TESTADO POR SOFTWARE | Testar leitura e gravação autorizada na unidade física |
| Protocolo v2 | Chamadas prévias e novas com mesma porta e tamanho | Byte 21 distingue `FF` da família `80–83`; buffers continuam 14/33 B e FPort 10. Decoder atual rejeitou chamada anterior de CRC válido e revisão de tipo desconhecida. O decoder original `8dc6d32` compilado separadamente rejeitou chamadas novas de 120 e 300 s. Sessão antiga após reboot e duplicatas também foram rejeitadas | TESTADO POR SOFTWARE | Atualização coordenada dos componentes reais e confirmação de nonce/DR |
| Radioenge e TTN | Perfil real indefinido, parâmetros declarativos | Gate AU915/US915/EU868 em Flask e Node-RED, incluindo DR, RX2, classe C, dwell AU915 e capacidade efetiva; dry-run e exclusividade de replace preservados | TESTADO POR SOFTWARE · PENDENTE DE CONFIGURAÇÃO | Região, modem, DR, canais, RX2, filas e credenciais reais |
| HTTP e e-paper | Parser podia usar o tamanho disponível além do corpo declarado, além do panic GET→POST. Quadro de chamada podia sobreviver ao prazo em mailbox | Recepção limitada com entrega ao parser apenas da requisição declarada e manutenção da lista de cabeçalhos. GET→POST/NVS emulados passaram. Worker revalida o deadline de chamada antes de atualizar o display | IMPLEMENTADO · COMPILADO · SIMULADO (HTTP/NVS) | Validar HTTP/NVS, BUSY, refresh e recuperação na placa. Um painel indisponível pode conservar a última imagem |
| Wokwi | Só compilado | Extensão Wokwi 4.1.0 no VS Code com Serial RFC2217. Boot, disponibilidade, fila, mudança de posição, chamada, cancelamento/reuso, perda de enlace, RX inválido/duplicado e retorno à configuração. Na correção final, GET, POST comum e segmentado, reboot e persistência de NVS emulada passaram. Uma chamada nominal de 120 s foi observada expirar em cerca de 123 s de relógio de parede (consulta a cada 3 s). O build final também passou no caso acelerado, com 112 s já decorridos | SIMULADO | Inspeção visual do botão longo e dos sinais dos LEDs. Radioenge, motor de potência e SSD1680 ficaram fora da simulação |
| Flask, SQL e integrações | Trânsito local testado, serviços da equipe pendentes | Testes de concorrência, escritores externos, fila e dashboards mantidos. Dry-run em Node-RED 4.1.18 com Flask e PostgreSQL descartável | TESTADO POR SOFTWARE · PENDENTE DE INTEGRAÇÃO EXTERNA | Configurar instâncias, link Telegram, contratos de reserva e quantidade de pagers |
| Ferramentas e pacote | Diagnóstico manual disperso | Gerador de RX, analisador de Serial com fixture sintética, detecção de Flash e ZIP de código identificado pelo commit | IMPLEMENTADO · TESTADO POR SOFTWARE | Usar dados reais no ensaio de bancada |

O servidor HTTP coleta no máximo 2.048 B de cabeçalhos e 1.152 B de corpo, em até 2 s de entrada. A memória do cliente é liberada ao finalizar. O display continua com uma tarefa e uma mailbox de uma posição. Ao consumir o quadro e antes de enviar a imagem, o worker verifica o fim da chamada com comparação segura no rollover. Um refresh físico já disparado pode terminar depois do prazo, e a tarefa de saídas mantém seu prazo independente. Watchdog e brownout foram preservados.

O layout de 16 MiB é idêntico ao anterior. Ambos têm NVS em `0x9000`, seleção OTA em `0xe000` e app0 em `0x10000`, com segundo slot alinhado. Se uma placa já tem layout diferente, confira a NVS e os dados antes de migrar. O preflight identifica capacidade, mas não valida tabelas instaladas por outros projetos. Incompatibilidades podem impedir boot antes de qualquer log. [Pinagem, partições e aceitação física](HARDWARE_ACCEPTANCE.md)

## Builds e testes

| Ambiente | Flash configurada | RAM estática | Flash usada | Slot | Ocupação | Margem |
|---|---:|---:|---:|---:|---:|---:|
| `esp32s3_8mb` | 8 MiB | 52.568 B | 1.230.659 B | 3.342.336 B | 36,8% | 2.111.677 B |
| `esp32s3_16mb` | 16 MiB | 52.568 B | 1.230.659 B | 6.553.600 B | 18,8% | 5.322.941 B |
| `esp32s3` | 16 MiB | 52.568 B | 1.230.659 B | 6.553.600 B | 18,8% | 5.322.941 B |
| `meta3` | 16 MiB | 52.568 B | 1.230.779 B | 6.553.600 B | 18,8% | 5.322.821 B |

Os quatro builds usam Arduino 3.3.0, GxEPD2 1.6.9, U8g2 1.8.0, Adafruit GFX 1.12.6 e QRCodeGFX 1.0.0, sem dependência obrigatória de PSRAM. Os cabeçalhos físicos indicam DIO a 80 MHz. Avisos do core PlatformIO e do relatório auxiliar `esp-idf-size --ng` apareceram em compilações, sem impedir checagem de espaço ou geração dos artefatos. [Orçamento de memória](MEMORY_BUDGET.md)

- Python: **28 testes aprovados**, incluindo PostgreSQL descartável, 480 entradas de estresse, concorrência, escrita externa, filas, integração, perfis, segurança do upload e ferramentas de bancada.
- C++: protocolo/expiração/rollover/HTTP e driver Radioenge simulados, todos aprovados com `-Wall -Wextra -Werror`. 1.200 transições e 1.200 duplicatas. Decoder histórico testado à parte com o fonte original do commit `8dc6d32`.
- JavaScript e Node-RED: matriz de rádio e funções aprovadas, com execução de runtime em dry-run local e sem broker real. PostgreSQL oficial e schema preservados.
- O log sintético de teste contém exemplos de watchdog, falta de heap/stack e fragmentação. O analisador os sinaliza e diferencia ausência de amostras. Um log sem dados ou duração insuficiente não certifica a bancada.

## Entrega e pendências

O ZIP de fontes é gerado com `python3 tools/package_bench.py` a partir do commit local. O arquivo `BENCH_COMMIT.txt` identifica o hash integral. O ZIP exclui a cópia local do Git, caches, ambientes, segredos, bancos e binários. Os artefatos compilados ficaram separados no cache por ambiente. O commit mantém intactos os ZIPs originais, a `main` e a `origin/main`.

Sem os demais integrantes podem ser executados os builds, testes nativos, PostgreSQL descartável, dry-run, injeção Serial, análise de logs e roteiro Wokwi. A seguir permanecem a identificação e alimentação da placa real, pinagem final, os sinais físicos e o ensaio de 24 h. Em particular, os 64 KiB de heap interno e 1 KiB de margem de stack no pior cenário precisam ser medidos fisicamente. Também aguardam configuração final o TTN, a exclusividade da fila, Grafana, Telegram e reservas. [Roteiro de bancada](BENCH_QUICKSTART.md) · [Checklist de integrações](INTEGRATION_READINESS.md) · [Migração do protocolo](PROTOCOL_MIGRATION.md)
