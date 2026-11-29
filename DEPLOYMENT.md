# Instalação e demonstração

## Flask e PostgreSQL

Use Python 3.10 ou superior. Instale as dependências de `requirements.txt` no ambiente virtual existente ou em um novo ambiente. Inicie com `flask --app app run` em desenvolvimento. No ambiente compartilhado, mantenha o Flask e o Node-RED na rede interna, use HTTPS quando estiverem em hosts diferentes e proteja as rotas administrativas com o mecanismo de acesso da equipe.

| Variável Flask | Valor |
|---|---|
| `DB_HOST`, `DB_PORT`, `DB_NAME`, `DB_USER`, `DB_PASSWORD` | Parâmetros PostgreSQL entregues pela equipe. O Flask exige TLS |
| `TTN_APP_ID` | ID exato dos tópicos MQTT. Inclua `@tenant` se aparecer no console do TTN |
| `PAGER_GATEWAY_TOKEN` | Segredo HTTP igual no Flask e no Node-RED |

Use `.env.example` como catálogo e rode `python pager_settings.py` para verificar presença e validade sem imprimir valores. Defina `PAGER_CALL_TIMEOUT_SECONDS=120` no Flask. Os parâmetros `PAGER_ETA_*` são opcionais. O PostgreSQL oficial já está provisionado. A inicialização do Flask não executa DDL. `schema.sql` é a referência para um banco isolado com uma tabela `public.clientes` pré-existente. Use `python db.py` apenas quando provisionar um banco de desenvolvimento separado. Grafana usa uma conta somente leitura.

## Node-RED e TTN

1. Importe `integrations/node-red/fluxos_pager.json` no Node-RED 4. O modo padrão `dry-run` funciona com loopback, segredo local e aplicação de teste. Ele produz um candidato no debug **Resumo dos downlinks** e mantém o broker desconectado. `disabled` suspende o fluxo.
2. Para uso real, configure o mesmo `TTN_APP_ID`, `PAGER_DOWNLINK_MODE` e perfil de rádio nos dois serviços. Defina host e tópicos no Node-RED. Preencha usuário e chave MQTT no editor (TLS validado) e marque `PAGER_TTN_MQTT_READY=1` depois da conferência. Sincronize os relógios dos servidores.
3. Verifique DevEUI, `device_id`, OTAA, classe C, região, RX2 e orçamento de rádio. Preencha `PAGER_TTN_REGION`, `PAGER_TTN_UP_DR`, `PAGER_TTN_UP_DWELL_TIME` para AU915, `PAGER_TTN_RX2_DR`, `PAGER_TTN_CLASS=C`, `PAGER_TTN_MAX_UP_BYTES` (mínimo 14) e `PAGER_TTN_MAX_DOWN_BYTES` (mínimo 33). Esses valores registram a verificação operacional e não reprogramam o modem. [Manual Radioenge](https://www.radioenge.com.br/wp-content/uploads/2021/08/Manual_LoRaWAN.pdf) · [Integração MQTT TTN](https://www.thethingsindustries.com/docs/integrations/other-integrations/mqtt/)
4. Confira payload, publicação e eventos em Live Data. Mantenha um publicador por pager A3 e atualize o firmware e o Flask juntos. A v1 em `down/push` continua disponível para consumidores legados, fora do fluxo operacional.

| Variável Node-RED | Valor |
|---|---|
| `PAGER_BACKEND_URL`, `PAGER_GATEWAY_TOKEN` | URL base do Flask e o mesmo segredo usado no Flask |
| `TTN_APP_ID`, `PAGER_DOWNLINK_MODE` | Mesmo valor nos dois serviços |
| `PAGER_TTN_MQTT_HOST` | Host MQTT sem URL ou porta |
| `PAGER_TTN_UPLINK_TOPIC`, `PAGER_TTN_EVENT_TOPIC` | `v3/<TTN_APP_ID>/devices/+/up` e `v3/<TTN_APP_ID>/devices/+/down/+` |
| `PAGER_BINDING_TTL_MINUTES` | Opcional, padrão 60. Acima do heartbeat |
| `PAGER_PUSH_MIN_INTERVAL_SECONDS` | Opcional, padrão 60, faixa 10–600 |

- **replace.** Requer `PAGER_TTN_QUEUE_EXCLUSIVE=1` em Flask e Node-RED. Substitui toda a fila do dispositivo, inclusive mensagens de terceiros.
- **push.** Antes de ativar e depois de cada reinício do gateway, confira a fila no TTN e acione **Autorizar push após verificar fila no TTN**. Pode haver mensagens de terceiros à frente do pager. O fluxo mantém apenas um envio próprio pendente e aguarda `down/sent` ou `down/failed` correspondente ao payload. Se o evento se perder, inspecione a fila antes de recuperar o fluxo. Uma data de snapshot antiga é descartada pelo firmware, mas ainda pode consumir airtime.
- **dry-run.** Injete um TTN fictício na função **Valida origem e prepara presença**, com `simulated: true`, timestamp UTC recente, FPort 10, o dispositivo do fixture e uma presença em Base64. Use apenas Flask e PostgreSQL de teste. Ative o debug para ver hora, dispositivo, entrada, estado, porta, tamanho e candidato codificado. Nenhuma credencial TTN é necessária.

O contexto local suporta 64 dispositivos. O gateway consulta o Flask a cada 10 s e percebe alterações diretas de outros escritores. O debug sinaliza conflitos de associação e chamadas sem horário. Para reproduzir a cadeia, confronte o registro SQL, a resposta de `/lora/snapshot`, o debug do gateway, os eventos do TTN, a linha `[RX]` da Serial, o resultado do display e o estado do motor/LED.

## Grafana

Crie uma fonte PostgreSQL somente leitura com TLS. Importe `integrations/grafana/dashboard_pager.json` (Classic) e associe a fonte durante a importação. Caso a instância use recursos v2, substitua as quatro ocorrências de `PAGER_POSTGRES_UID` em `dashboard_pager_v2.json` pelo UID da fonte. A versão da instância da equipe permanece a confirmar. [Modelos JSON](https://grafana.com/docs/grafana/latest/visualizations/dashboards/build-dashboards/view-dashboard-json-model/) · [Importação](https://grafana.com/docs/grafana/latest/visualizations/dashboards/build-dashboards/import-dashboards/)

Selecione um estabelecimento por nome. A fila mostra grupos e pessoas. Cancelamentos sem horário e atendimentos sem `served_at` ficam fora da série histórica porque seus períodos de permanência são desconhecidos. O ponto final com filtro até agora representa a fila atual. A espera média inclui chamadas com timestamps válidos. A distribuição de entrada conta também os cancelados. As consultas usam PostgreSQL padrão.

## Firmware e demonstração

```bash
python3 tools/detect_esp32.py --port /dev/cu.usbmodemXXX --reset usb-reset
# Se o detector recomendar 8 MiB
./.venv-esp32/bin/pio run -d esp32 -e esp32s3_8mb
# Simulação Wokwi
./.venv-esp32/bin/pio run -d esp32 -e meta3
```

Para 16 MiB, use `esp32s3_16mb`. O alias `esp32s3` mantém o layout de 16 MiB anterior. O preflight de upload exige porta explícita e Flash física do mesmo tamanho do perfil. Siga a [migração coordenada](PROTOCOL_MIGRATION.md) e o [roteiro rápido](BENCH_QUICKSTART.md).

Quando a gravação estiver autorizada, siga [HARDWARE_ACCEPTANCE.md](HARDWARE_ACCEPTANCE.md). Conecte pelo SoftAP ou pela rede do estabelecimento. Salve nome do pager, ID e nome do local e, se definido pela equipe, o link público do Telegram com até 60 bytes. Marque **Habilitar LoRaWAN** somente após conferir o perfil físico. Configurações antigas começam com o rádio desabilitado até essa confirmação. Associe no Flask o `device_id` do TTN que corresponde à etiqueta do modem.

Para demonstrar, comece em disponibilidade e use os dados de teste acordados pela equipe. Adicione dois grupos, avance a fila, faça a chamada e confira a expiração. Repita com cancelamento, reutilização, perda de enlace e pagers em estabelecimentos distintos. Registre os resultados de Wi-Fi/NVS, QR, e-paper, rádio, motor e LED no procedimento de aceitação.

## Testes locais

```bash
.venv/bin/python -m unittest discover -s tests -v
node tests/test_node_red.js
c++ -std=c++17 -Wall -Wextra -Werror -I esp32/src \
  esp32/test/test_pager_protocol.cpp esp32/src/pager_protocol.cpp \
  esp32/src/pager_session.cpp -o /tmp/test_pager_a3
c++ -std=c++17 -Wall -Wextra -Werror -I esp32/test/native -I esp32/src \
  esp32/test/test_lora_modem.cpp esp32/src/lora_modem.cpp \
  esp32/src/pager_protocol.cpp -o /tmp/test_lora_modem
/tmp/test_lora_modem
/tmp/test_pager_a3
```

Para incluir SQL e concorrência, crie um PostgreSQL descartável vazio em loopback com nome começando em `pager_a3_test`. Defina o DSN em `PAGER_TEST_POSTGRES_DSN` e rode a mesma suíte. Os testes criam e removem seu fixture nesse banco.
