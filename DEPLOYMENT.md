# Instalação e demonstração

## Flask e PostgreSQL

Use Python 3.10 ou superior. Instale as dependências de `requirements.txt` no ambiente virtual existente ou em um novo ambiente. Inicie com `flask --app app run` em desenvolvimento. No ambiente compartilhado, mantenha o Flask e o Node-RED na rede interna, use HTTPS quando estiverem em hosts diferentes e proteja as rotas administrativas com o mecanismo de acesso da equipe.

| Variável Flask | Valor |
|---|---|
| `DB_HOST`, `DB_PORT`, `DB_NAME`, `DB_USER`, `DB_PASSWORD` | Parâmetros PostgreSQL entregues pela equipe. O Flask exige TLS |
| `TTN_APP_ID` | ID exato dos tópicos MQTT. Inclua `@tenant` se aparecer no console do TTN |
| `PAGER_GATEWAY_TOKEN` | Segredo HTTP igual no Flask e no Node-RED |

O PostgreSQL oficial já está provisionado. A inicialização do Flask não executa DDL. `schema.sql` é a referência para um banco isolado com uma tabela `public.clientes` pré-existente. Use `python db.py` apenas quando provisionar um banco de desenvolvimento separado. Grafana usa uma conta somente leitura.

## Node-RED e TTN

1. No Node-RED 4, importe `integrations/node-red/fluxos_pager.json`. Os nós são nativos. Configure as variáveis abaixo no ambiente do processo.
2. Abra **TTN · preencher credenciais no editor**. Preencha usuário MQTT e chave com permissão de ler eventos e escrever downlinks. Mantenha TLS e a validação de certificado. As credenciais ficam no armazenamento do Node-RED.
3. Confira DevEUI, `device_id`, OTAA, região, classe C e capacidade de FPort 10 no Console do TTN. [Integração MQTT](https://www.thethingsindustries.com/docs/integrations/other-integrations/mqtt/)
4. Use um só publicador e uma fila de downlink exclusiva para cada pager v2. `down/replace` substitui todos os downlinks pendentes do dispositivo. Alinhe a exclusividade antes de ativar o fluxo. O caminho `down/push` segue disponível para dispositivos v1 independentes.

| Variável Node-RED | Valor |
|---|---|
| `PAGER_BACKEND_URL` | URL base do Flask vista pelo Node-RED |
| `PAGER_GATEWAY_TOKEN` | Mesmo segredo do Flask |
| `TTN_APP_ID` | Mesmo ID do Flask |
| `PAGER_TTN_MQTT_HOST` | Host do TTN, sem URL ou porta |
| `PAGER_TTN_UPLINK_TOPIC` | `v3/<TTN_APP_ID>/devices/+/up` |
| `PAGER_TTN_FAILED_TOPIC` | `v3/<TTN_APP_ID>/devices/+/down/failed` |
| `PAGER_BINDING_TTL_MINUTES` | Opcional, padrão 60. Mantenha acima do heartbeat |
| `PAGER_DRY_RUN` | `1` para testar o fluxo sem publicar downlinks no MQTT |

O gateway mantém até 64 associações em memória e as recupera via presença após reiniciar. **Consulta periódica e manual** dispara uma leitura dos pagers conhecidos. Em dry-run, conecte um inject de teste à função **Valida origem e prepara presença**. Use tópico `v3/<TTN_APP_ID>/devices/<device_id>/up`, `simulated: true`, `received_at` UTC atual, `end_device_ids` e `uplink_message` com FPort 10 e um [vetor de presença](PROTOCOL.md) em Base64. Ative **Resumo dos downlinks**. Perdas silenciosas são recuperadas na presença seguinte.

## Grafana

Crie uma fonte PostgreSQL somente leitura com TLS. Importe `integrations/grafana/dashboard_pager.json` (Classic) e associe a fonte durante a importação. Caso a instância use recursos v2, substitua as quatro ocorrências de `PAGER_POSTGRES_UID` em `dashboard_pager_v2.json` pelo UID da fonte. A versão da instância da equipe permanece a confirmar. [Modelos JSON](https://grafana.com/docs/grafana/latest/visualizations/dashboards/build-dashboards/view-dashboard-json-model/) · [Importação](https://grafana.com/docs/grafana/latest/visualizations/dashboards/build-dashboards/import-dashboards/)

Selecione um estabelecimento por nome. A fila mostra grupos e pessoas. Cancelamentos sem horário e atendimentos sem `served_at` ficam fora da série histórica porque seus períodos de permanência são desconhecidos. O ponto final com filtro até agora representa a fila atual. A espera média inclui chamadas com timestamps válidos. A distribuição de entrada conta também os cancelados. As consultas usam PostgreSQL padrão.

## Firmware e demonstração

```bash
cd esp32
../.venv-esp32/bin/pio run -e esp32s3
../.venv-esp32/bin/pio run -e meta3
```

Quando a gravação estiver autorizada, siga [HARDWARE_ACCEPTANCE.md](HARDWARE_ACCEPTANCE.md). Conecte pelo SoftAP ou pela rede do estabelecimento. Salve nome do pager, ID e nome do local e, se definido pela equipe, o link HTTPS oficial com até 60 bytes. Associe no Flask o `device_id` do TTN que corresponde à etiqueta do modem.

Para demonstrar, comece em disponibilidade e use os dados de teste acordados pela equipe. Adicione dois grupos, avance a fila, faça a chamada e confira a expiração. Repita com cancelamento, reutilização, perda de enlace e pagers em estabelecimentos distintos. Registre os resultados de Wi-Fi/NVS, QR, e-paper, rádio, motor e LED no procedimento de aceitação.

## Testes locais

```bash
.venv/bin/python -m unittest discover -s tests -v
node tests/test_node_red.js
c++ -std=c++17 -Wall -Wextra -Werror -I esp32/src \
  esp32/test/test_pager_protocol.cpp esp32/src/pager_protocol.cpp \
  esp32/src/pager_session.cpp -o /tmp/test_pager_a3
/tmp/test_pager_a3
```

Para incluir SQL e concorrência, crie um PostgreSQL descartável vazio em loopback com nome começando em `pager_a3_test`. Defina o DSN em `PAGER_TEST_POSTGRES_DSN` e rode a mesma suíte. Os testes criam e removem seu fixture nesse banco.
