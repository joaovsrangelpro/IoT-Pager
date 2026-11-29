# Protocolo LoRaWAN do IoT Pager

O Flask calcula o estado operacional. O Node-RED recebe a presença do TTN, consulta o Flask e publica na fila de downlinks do dispositivo. O modem Radioenge entrega linhas `RX:<hex>:<porta>:<rssi>:<snr>` pela UART. Os dois sentidos usam FPort 10 e inteiros big-endian. O CRC-8/SMBUS usa polinômio `0x07`, valor inicial e XOR final `0x00`, sem reflexão. A sessão LoRaWAN provê a integridade e o roteamento por dispositivo.

## Uplink v2 (14 bytes)

| Bytes | Tipo | Significado |
|---|---|---|
| 0 | U8 | `0x82` entrada no modo LoRa, `0x83` heartbeat ou `0x84` recuperação |
| 1–8 | U64 | ID do estabelecimento, de 1 a `9223372036854775807` |
| 9–12 | U32 | Nonce aleatório e diferente de zero |
| 13 | U8 | CRC dos bytes 0–12 |

O destino vem de `end_device_ids.device_id` do TTN. O DevEUI é lido pela UART para comissionamento. O nome amigável, o nome do estabelecimento e o link oficial do QR são configurações locais. Em `POST /lora/presence`, o Node-RED envia `device_id`, `f_port` e `frm_payload` em Base64. O Flask valida e retorna dispositivo, estabelecimento, nonce e motivo.

## Downlink v2 (33 bytes)

| Bytes | Tipo | Significado |
|---|---|---|
| 0 | U8 | Nibble alto `2` para a versão. Nibble baixo com o estado |
| 1–8 | U64 | ID do estabelecimento |
| 9–16 | U64 | ID da última entrada aplicável. Zero para disponível sem associação local |
| 17–18 | U16 | Posição de 1 a 65.535 enquanto aguarda. Zero nos demais estados |
| 19–20 | U16 | Quantidade de grupos aguardando |
| 21 | U8 | Em `waiting`, ETA 0–254 min ou 255 para indisponível. Em `served`, `0x80 OR (duração >> 7)`. Nos demais estados, 255 |
| 22–25 | U32 | Segundos Unix UTC da consulta no PostgreSQL |
| 26–27 | U16 | Em `served`, sete bits baixos da duração na parte alta da palavra, seguidos de nove bits da idade em segundos. Zero nos demais estados |
| 28–31 | U32 | Nonce do último uplink validado |
| 32 | U8 | CRC dos bytes 0–31 |

| Byte 0 | Estado | Significado |
|---|---|---|
| `20` | `waiting` | Entrada aguardando e posição válida. LED verde |
| `21` | `served` | Chamada dentro da janela configurada pelo backend. Motor e LED vermelho pulsantes |
| `22` | `cancelled` | Cancelamento. Mensagem por 12 s, seguida de disponibilidade |
| `23` | `available` | Sem entrada aplicável, chamada vencida ou atendimento sem horário confiável |
| `24` | `unavailable` | Conflito de associação, entrada zero e saídas desligadas |

Os IDs positivos abrangem a faixa do `BIGINT` oficial e viajam como strings decimais no JSON para manter a precisão no JavaScript. A contagem de pessoas é a soma de `party_size` e consta do HTTP, da fila web e do Grafana. O rádio leva a contagem de grupos. Filas acima de 65.535 grupos geram erro por pager. O valor de tempo U32 requer revisão antes de 2106.

`POST /lora/snapshot` recebe de 1 a 64 objetos com `device_id`, `establishment_id` (string) e `nonce` (inteiro). A resposta reúne `downlinks` e `errors`, com métricas da fila, `server_epoch`, `expires_epoch`, modo de publicação, `payload_hex`, `topic` e `body`. `issue` sinaliza `conflicting_assignment` ou `invalid_served_at` quando há inconsistência. `GET /establishments/<id>/lora/downlinks?version=2&device_id=<id>&nonce=<n>` usa a mesma consulta para um pager. As rotas v2 exigem `Authorization: Bearer <PAGER_GATEWAY_TOKEN>`. Os snapshots levam dados operacionais da fila sem informações de identidade, reserva ou Telegram.

## Sincronização e expiração

A fila usa `joined_at, id` entre os grupos aguardando. A associação por modem é a mais recente globalmente por `joined_at DESC, id DESC`. Se pertencer a outro estabelecimento, a configuração anterior recebe disponibilidade com entrada zero. Uma única consulta fornece os dados e a hora da leitura. Se mais de uma entrada está aguardando pelo mesmo modem, ou se um vínculo terminal mais novo encobre outro aguardando, o gateway indica indisponibilidade sem expor a entrada. A estimativa usa a média dos intervalos entre chamadas válidas nos últimos 30 dias no local. Descarta intervalos fora de 1 s a 30 min, requer pelo menos três intervalos e multiplica a média pela posição. A tela sinaliza a estimativa aproximada ou indisponível.

O Flask determina o vencimento a partir de `served_at` e de `PAGER_CALL_TIMEOUT_SECONDS`, provisoriamente 120 s, faixa 1–511. Em `served`, `idade = campo26 & 0x1FF` e `duração = ((byte21 & 3) << 7) OR (campo26 >> 9)`. A idade precisa ser menor que a duração. A janela começa no horário oficial da chamada truncado para segundos inteiros. O firmware desconta idade e uma margem de transporte, conservando o menor prazo local já observado para a mesma entrada. Altere a configuração entre sessões de atendimento, quando já tiverem vencido todas as chamadas anteriores sob a maior das duas janelas. Assim a troca de política não reinterpreta registros recentes após reinício.

Após boot ou reconexão, o primeiro downlink precisa ecoar o nonce em até 45 s. O firmware usa o relógio do servidor com margem baseada no tempo de ida e volta. Havendo NTP, rejeita timestamps incompatíveis. Na sessão exige timestamps crescentes e compara com o relógio estimado. A repetição da mesma chamada jamais amplia seu prazo. O firmware desliga os alertas localmente mesmo sem receber a expiração. Dados da antiga NVS ficam fora do estado operacional.

Por padrão o firmware envia presença a cada 15 min, com duas tentativas limitadas de recuperação após 60 s e depois 120 s. Uma perda detectada do modem ou 35 min sem dado fresco torna o estado desatualizado. A consulta periódica do Node-RED, a cada 10 s, acompanha mudanças de qualquer escritor do PostgreSQL. Há deduplicação e uma nova tentativa após falha explícita. O mínimo entre envios em `replace` é 10 s. `push` usa pelo menos o intervalo configurado e aguarda evento terminal do TTN.

O perfil de rádio precisa comportar pelo menos 14 B no uplink e 33 B no downlink, com margem para FOpts quando necessário. Confirme plano regional, canais, dwell time, DR de uplink e RX2 da classe C no dispositivo real. US915 DR0, por exemplo, oferece apenas 11 B de aplicação no uplink. Alguns modos AU915 com dwell time e DR baixo também podem limitar a carga. As chaves e a configuração de rádio permanecem no modem e no TTN. [LoRa Alliance](https://resources.lora-alliance.org/technical-specifications/rp002-1-0-4-regional-parameters) · [Planos TTN](https://www.thethingsnetwork.org/docs/lorawan/frequency-plans/) · [US915](https://www.thethingsnetwork.org/docs/lorawan/regional-parameters/us915/)

A cadência padrão é de laboratório com orçamento suficiente. A rede comunitária publica 30 s de airtime de uplink e 10 downlinks por dispositivo por dia. Ajuste `PAGER_HEARTBEAT_MINUTES` e `PAGER_STALE_MINUTES` nas flags do PlatformIO e `PAGER_BINDING_TTL_MINUTES` no Node-RED para o plano adotado. Cada mudança publicada também consome downlink. [Política e calculadora TTN](https://www.thethingsnetwork.org/airtime-calculator)

## Migração v1 e v2 anterior

O GET antigo sem `version=2` continua retornando v1 em `down/push`. O downlink v1 usa `01 | estabelecimento U32 | entrada U32 | posição U16 | status U8 | CRC`. A presença v1 usa `81 | estabelecimento U32 | última entrada U32 | motivo U8 | CRC`. Os estados v1 são 0, 1 e 2. A atualização de confiabilidade mantém FPort e tamanhos do v2, mas os bytes de atendimento do v2 anterior não têm prazo explícito. O firmware novo recusa esse formato de chamada e o anterior recusa chamadas novas. Troque gateway, Flask e firmware em conjunto e descarte os downlinks antigos da fila do pager de teste após verificar a propriedade da fila. Ao migrar cada pager, desative o publicador antigo, confirme classe C, grave o firmware v2 e confira a presença em FPort 10. O firmware A3 exige v2 para operar e verificar a validade da chamada. A alternativa CSV do ZIP foi substituída pelo teste serial binário.

## Vetores de teste

| Mensagem | Hexadecimal |
|---|---|
| Presença, estabelecimento 4294967299 e nonce 123 | `8200000001000000030000007B67` |
| Fila, IDs acima de 32 bits e nonce 123 | `2000000001000000037FFFFFFFFFFFFFFF000200070968E7780000000000007B00` |
| Chamada da entrada 42 com 20 s de idade | `210000000000000003000000000000002A000000088068E77802F0140000007BD6` |
| Disponível sem associação | `230000000000000003000000000000000000000000FF68E7780000000000007B39` |

Os vetores comuns ficam em `tests/fixtures/pager_vectors.inc`.
