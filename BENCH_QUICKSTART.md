# Roteiro rápido de bancada

Execute a partir da raiz. Use um banco descartável e Node-RED em dry-run nas primeiras verificações. A gravação exige autorização, placa identificada e perfil correto.

```sh
PIO=./.venv-esp32/bin/pio
PORT=/dev/cu.usbmodemXXX
python3 tools/detect_esp32.py --port "$PORT" --reset usb-reset
# Copie o perfil informado pelo detector, por exemplo
TARGET=esp32s3_8mb
```

No CH343, o detector usa `--reset default-reset`. Ajuste também `board_upload.before_reset` do perfil para `default_reset` e confirme se o monitor usa USB CDC nativa ou UART0. Se a porta mudar após BOOT/RESET, rode `$PIO device list` novamente. O detector usa esptool 5 `flash-id`, sem gravar a Flash. O preflight do PlatformIO exige porta serial explícita e capacidade física igual à do perfil. A capacidade não identificada interrompe a gravação.

| Etapa | Pré-condição | Procedimento ou comando | Esperado / resposta a falha |
|---|---|---|---|
| 1. Identificar placa | Placa sem carga e conectores visíveis | Confira revisão, módulo e porta com `$PIO device list` | ESP32-S3 identificado. Se duvidoso, confira etiqueta e manual, sem gravar |
| 2. Detectar Flash | Cabo de dados e monitor fechado | `python3 tools/detect_esp32.py --port "$PORT" --reset usb-reset` | 8 ou 16 MiB. Se falhar, confira cabo, BOOT/RESET, porta e adaptador |
| 3. Selecionar | Detecção concluída | `TARGET=esp32s3_8mb` ou `TARGET=esp32s3_16mb`, de acordo com a capacidade | Perfil exato. O alias `esp32s3` mantém 16 MiB para compatibilidade |
| 4. Pinagem e alimentação | Placa sem energia | Confira GPIOs, revisão da UART, LED e fonte pelo [checklist elétrico](HARDWARE_ACCEPTANCE.md) | GND e nível lógico conferem. Se falhar, corrija o circuito antes de energizar |
| 5. Compilar | PlatformIO local | `$PIO run -d esp32 -e "$TARGET"` | `SUCCESS`. Se falhar, confira o log e o perfil |
| 6. Gravar | Autorização e placa detectada | `$PIO run -d esp32 -e "$TARGET" -t upload --upload-port "$PORT"` | Preflight confirma a Flash antes de gravar. Se negar, corrija porta/perfil. Evite limpar a NVS |
| 7. Monitor | Upload terminado | `$PIO device monitor -d esp32 -e "$TARGET" --port "$PORT" --baud 115200` | Boot e prompt Serial. Reconfirme a porta se ela mudar |
| 8. Estado | Monitor aberto | Envie `status` | Modo, dispositivo e modem |
| 9. Recursos | Aplicação inicializada | Envie `mem`. Para coleta, `mem on` e `mem off` | Flash física, heap, bloco contíguo, stacks e reset. Se abaixo das metas, guarde log e isole a carga |
| 10. Wi-Fi | SSID provisionado ou SoftAP | Envie `wifi`. No SoftAP, leia a tela ou segure o botão e envie `provision ap`. Abra o IP apresentado | Formulário e `/resources` acessíveis. Se indisponível, confira SSID, IP e rede |
| 11. NVS | Formulário acessível | Salve nome e ID. Clique **Reiniciar ESP32** e envie `status` | Mesmos campos após boot. Se falhar, confira resposta HTTP e alimentação |
| 12. Display | Modo Wi-Fi e GPIOs conferidos | Com botão pressionado, `diag on`, depois `diag display` e `diag tela 0` a `diag tela 6` | BUSY e estados visíveis. Se falhar, confira SPI, reset e driver |
| 13. Botão | Diagnóstico habilitado | `diag botao` com e sem pressão. Em LoRa, pressione três segundos | Leitura alterna e o pressionamento longo retorna ao Wi-Fi |
| 14. LED | RGB ligado | `diag led` | Azul por 1 s. Se falhar, confira DIN, alimentação e tipo de LED |
| 15. UART | Níveis de TX/RX conferidos | `diag uart` | Detecção por AT, sem JOIN em diagnóstico. Se falhar, confira cruzamento TX/RX e baud 9600 |
| 16. Modem | UART funcional | Confira DevEUI em `status` | DevEUI corresponde ao Console TTN. Fases de rede dependem da etapa 19 |
| 17. Injeção | `diag on` e estabelecimento salvo | Envie `diag sync` e cole uma linha RX gerada abaixo em até 45 s | Aceita snapshot válido e rejeita CRC incorreto. Na build física a injeção não atua nas saídas |
| 18. Motor | Driver, proteção, fonte e polaridade aprovados | Recompile com `PAGER_MOTOR_ENABLED=1` e polaridade correta, grave com autorização. Envie `diag motor` | Pulso de 1 s e desligamento. Se falhar, volte para o perfil seguro e investigue |
| 19. TTN | Perfil real da equipe | Preencha o Console TTN e use `python3 pager_settings.py` com variáveis locais | Classe C e pelo menos 14 B/33 B efetivos. Se faltar confirmação, mantenha rádio e publicação desabilitados |
| 20. Rádio real | Modem provisionado e perfil confirmado | Habilite LoRaWAN no formulário e envie `lora`. Observe Live Data | JOIN/presença FPort 10. Se falhar, confronte DevEUI, região, DR, RX2 e Serial |
| 21. Node-RED | Flask local e banco de teste | `flask --app app run`. Importe `integrations/node-red/fluxos_pager.json` e faça dry-run | Candidato de downlink sem conexão ao broker. Habilite modo real só com configuração confirmada |
| 22. Grafana | Fonte PostgreSQL somente leitura | Importe `integrations/grafana/dashboard_pager.json` ou a variante v2 | Painéis filtram por local. Se falhar, confira versão, fonte e macros |
| 23. Telegram | Fluxo e link oficial da equipe | Salve o link público do Telegram e teste leitura do QR e uma operação acordada | Bot e metadados preservados. QR opcional enquanto falta a URL |
| 24. Ponta a ponta | Etapas necessárias concluídas | Em dados de teste, associe pager, mova posição, atenda, espere vencer, cancele e reutilize. Rode `python3 tools/analyze_bench_log.py serial.txt` | Estados, saída e logs coerentes. Use [aceitação física](HARDWARE_ACCEPTANCE.md) para registrar evidências e o ensaio de 24 h |

Para escrever a linha RX (adapte o ID ao salvo):

```sh
python3 tools/pager_test_payload.py waiting --establishment 3 --entry 42 --position 2 --groups 4
python3 tools/pager_test_payload.py served --establishment 3 --entry 42 --timeout 120
python3 tools/pager_test_payload.py invalid --establishment 3
```

O gerador também oferece `available`, `cancelled`, `unavailable`, `stale` e `expired`. Para `stale` e `expired`, sincronize e aceite primeiro um snapshot recente. O gerador emite uma carga válida com timestamp passado para testar rejeição. Gere mensagens com segundos diferentes quando a ordem precisar avançar. Reenvie uma linha idêntica para testar duplicação. `diag off` fecha o diagnóstico. As demais ferramentas e detalhes de infraestrutura estão em [DEPLOYMENT.md](DEPLOYMENT.md).

## Wokwi sem placa

1. Compile `$PIO run -d esp32 -e meta3`. Abra `esp32/` no VS Code e execute **Wokwi: Start Simulator**. Se o SDK pedir licença, use **Wokwi: Request a New License**. Para RFC2217, adicione localmente `rfc2217ServerPort = 42955` sob `[wokwi]` e conecte com `./.venv-esp32/bin/python -m serial.tools.miniterm rfc2217://127.0.0.1:42955 115200`. [Configuração Wokwi](https://docs.wokwi.com/vscode/project-config)
2. Confira boot, `status`, `mem` e configuração HTTP em `http://localhost:8180` quando o gateway Wokwi e o Wi-Fi estiverem ativos. Use o ID padrão 1 ou o ID gravado em NVS.
3. Apenas em `meta3`, `diag on` seguido de `diag sync` abre a sessão simulada de 45 s, nonce 1, sem UART de rádio. Cole `available`, `waiting` com posição 2 e depois 1, e `served` com 120 s. Confira `Tela:` em `status`, verde na fila, vermelho e LED amarelo pulsantes na chamada, e ambos desligados após expirar. Com `--age 112` é possível fazer uma verificação rápida da expiração pela hora original.
4. Reenvie uma linha idêntica, teste CRC inválido e use `diag link off` para perda de enlace. `diag sync` restabelece a janela. Teste `cancelled`, outro ID de entrada, botão longo de três segundos, retorno ao Wi-Fi e reinício pelo simulador. `diag off` também retorna à configuração.
5. O diagrama representa ESP32-S3, botão, NeoPixel e o sinal lógico do motor por LED amarelo. O Radioenge, o acionamento de potência e o SSD1680 físico continuam para a bancada. O estado lógico da fila pode ser conferido pela Serial mesmo sem o e-paper. [Hardware Wokwi](https://docs.wokwi.com/getting-started/supported-hardware)
