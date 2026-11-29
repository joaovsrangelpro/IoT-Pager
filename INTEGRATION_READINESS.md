# Prontidão para integração A3

## Confirmações da equipe

O fluxo Telegram em desenvolvimento escreve diretamente no PostgreSQL e preenche `telegram_chat_id`. O QR deve abrir o Telegram. O link e os comandos definitivos ainda serão fornecidos. A responsabilidade pela geração de `reservation_code` segue aberta. A comunicação LoRa funcionou antes, mas a falha relatada após a integração ainda precisa ser reproduzida na bancada. O prazo provisório é 120 s.

A leitura periódica do Flask observa mudanças externas no próximo snapshot. O protocolo não envia os metadados de reserva e Telegram. Uma chamada externa com `served_at` nulo, anterior à entrada ou futuro não aciona o pager e produz `invalid_served_at`. A equipe precisa alinhar que atendimento grava estado e horário juntos.

## Contratos com escritores externos

- Reserva. O backend preserva qualquer `reservation_code` existente, inclusive nulo. O serviço que vier a gerá-lo deve acordar como trata colisões e duplicatas. O banco não possui unicidade nesse campo e o Flask não o usa como chave. Se o serviço encontrar duplicata, deve tratar como ambiguidade e conservar os valores até a decisão do responsável.
- Telegram. O fluxo do integrante é dono de `telegram_chat_id`. `INTEGER` suporta de −2.147.483.648 a 2.147.483.647. IDs fora da faixa exigem decisão futura da equipe. O Flask omite o campo nas operações comuns e aceita registros nulos. Os comandos do bot e o contrato de criação continuam externos.
- Associação. O Flask usa lock PostgreSQL transacional por modem normalizado, seguido de consulta de ativos e gravação. Um escritor direto que venha adotar a mesma convenção precisa obter `pg_advisory_xact_lock(hashtextextended('iot_pager:' || <id_normalizado>, 0))` **na transação da escrita**, repetir a consulta e respeitar `waiting` ocupado. A convenção é uma interface de coordenação proposta, sem DDL e sem assumir adoção pelos demais. O snapshot detecta duplicidade de espera, sinaliza indisponibilidade no pager e envia `conflicting_assignment` ao gateway, que registra o conflito. Nenhum registro de outro serviço é cancelado pelo fluxo.
- Migração. A carga LoRa v2 continua com 14 B no uplink e 33 B no downlink. O campo de chamada passou a transportar o prazo para que o firmware siga o Flask. Atualize firmware, Flask e Node-RED juntos antes de ativar chamadas reais. O funcionamento da fila web e os ensaios locais independem de Telegram, Grafana e credenciais TTN.

## Checklist central

| Informação | Confirmado / provisório | Onde preencher | Efeito se ausente | Bloqueia testes locais / integração real | Como validar |
|---|---|---|---|---|---|
| URL Telegram | Destino confirmado, URL aberta | Formulário do ESP32 | QR oculto | Não / apenas QR | Ler com dois celulares e verificar bot público |
| Fluxo e comandos Telegram | Node-RED direto no banco, comandos em definição | Ambiente do integrante | Testa-se por fixture SQL | Não / Telegram | Executar comandos acordados em dados de teste |
| Gerador de reserva | Responsável indefinido | Processo da equipe | Campo preservado, sem geração pelo pager | Não / criação real | Conferir formato, ausência e repetição com responsável |
| Associação e escritores | Flask serializa; externos ainda pendentes | Fluxo do integrante e convenção SQL | Conflito gera estado seguro | Não / exclusividade global | Tentar escrita concorrente em banco isolado |
| `served_at` externo | Campo oficial confirmado | Escritores de atendimento | Chamada sem timestamp fica indisponível para alerta | Não / chamadas desse escritor | Conferir atualização atômica no ambiente de teste |
| Aplicação TTN e IDs | Nenhum valor de produção neste repo | `TTN_APP_ID` e etiqueta/Console | Gateway real desabilitado | Não / sim | Comparar tópico, DevEUI e ID real |
| Região, DR e classe | Classe C requerida. Região/DR não confirmados | Modem/TTN, formulário e matriz `PAGER_TTN_*` | Sem rádio real e sem publicação habilitada | Não / sim | Validar canais, RX2 e 14 B/33 B no perfil real |
| Propriedade da fila | Não confirmada | `PAGER_DOWNLINK_MODE`, exclusividade em ambos os serviços | Mantém dry-run por padrão | Não / sim | Inspecionar publicadores e eventos no Console |
| MQTT | TLS, host e chave da aplicação pendentes | Node-RED e `.env` local | Sem broker real | Não / sim | Confirmar autenticação, leitura de eventos e fila |
| Flask e Node-RED da equipe | URL e instância pendentes | Ambiente de cada serviço | Loopback cobre teste | Não / sim | Confirmar HTTPS, segredo compartilhado e requisição |
| Grafana | Classic e v2 preparados | Grafana e UID PostgreSQL | Operação do pager continua | Não / apenas painel | Identificar versão, importar e comparar dados |
| GPIO e revisão ESP32 | Perfil provisório DevKitC-1 | `esp32/src/pager_pins.h` | Pinagem pode exigir revisão antes de energizar | Não / hardware | Conferir serigrafia, níveis, conectores e continuidade |
| Flash e PSRAM | Perfis 8/16 MiB, PSRAM dispensável, capacidade física a detectar | PlatformIO e medição `mem` | Compatibilidade de partição em aberto | Não / bancada | Rodar tools/detect_esp32.py antes da gravação e confirmar partição em mem |
| LED RGB | Assumido endereçável, brilho provisório 48/255 | Perfil de build e montagem | LED real sem aceite | Não / LED | Confirmar tipo, alimentação e DIN |
| Driver do motor | Polaridade e circuito pendentes, motor físico desabilitado | Perfil e circuito definitivo | Motor físico permanece desligado | Não / motor | Medir nível de reset, corrente e corte |
| Alimentação | Fonte e capacidade de pico pendentes | Montagem da equipe | Risco de brownout | Não / bancada | Medir picos com fonte e carga real |
| Quantidade de pagers | Gateway comporta 64 vínculos por ciclo, quantidade real pendente | Planejamento e orçamento TTN | Capacidade de demonstração em aberto | Não / escala | Contar módulos e testar sessões simultâneas |
| Prazo de atendimento | 120 s provisórios | `PAGER_CALL_TIMEOUT_SECONDS` no Flask | Padrão operacional já disponível | Não / aprovação da regra | Confirmar com a equipe e medir pela hora oficial |

Use [BENCH_QUICKSTART.md](BENCH_QUICKSTART.md) para a sequência da aula. Use [DEPLOYMENT.md](DEPLOYMENT.md) para preencher as variáveis. Use [HARDWARE_ACCEPTANCE.md](HARDWARE_ACCEPTANCE.md) para registrar a validação, inclusive as etapas físicas e o ensaio de 24 h.
