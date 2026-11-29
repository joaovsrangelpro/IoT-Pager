# Migração do Wokwi para ESP32-S3 físico — IoT Pager

Para gravação atual de 8 ou 16 MiB, use o [roteiro de bancada](../BENCH_QUICKSTART.md). Os parâmetros abaixo registram a migração histórica.

Este documento registra a migração original da placa. Para o firmware A3
atual, consulte [modos Wi-Fi/LoRa](MODOS_WIFI_LORA.md) e
[aceitação física](../HARDWARE_ACCEPTANCE.md), incluindo o circuito do motor,
RGB externo, QR e diagnóstico. Os resultados datados abaixo são da versão
anterior e do ESP32 sem periféricos.

Migração do firmware de configurações (`esp32/src/main.cpp`) da simulação
Wokwi para uma placa ESP32-S3 real. A lógica, as rotas HTTP e o formato de
gravação na NVS foram preservados. A simulação continua funcionando pelo
ambiente `meta3`.

## 1. O que o firmware faz (escopo real da migração)

O firmware deste repositório é o **servidor de configurações do IoT Pager**:

- Wi-Fi em modo estação;
- servidor HTTP na porta 80 (`GET /`, `POST /config`, `GET /status`, `POST /restart`);
- persistência de `device_name` e `establishment_id` na **NVS** (`Preferences`,
  namespace `pager`, chave `config`);
- reinício por software (`ESP.restart()`).

Ele **não** usa GPIOs, sensores, LEDs, LED RGB, Telegram, NTP nem arquivos no
LittleFS, e não há pasta `data/`, `ajustes.json` ou `ajustes.html`. Esses itens
não foram criados, para não inventar funcionalidades fora da migração.

## 2. Placa identificada

Identificação automática via `esptool flash-id` (somente leitura) e descritor USB:

| Item | Valor detectado |
|---|---|
| Chip | ESP32-S3 (QFN56), revisão v0.2 |
| CPU | Dual core + LP core, 240 MHz |
| Rádio | Wi-Fi 2,4 GHz, BT 5 (LE) |
| Cristal | 40 MHz |
| Flash | 16 MB, quad (eFuse), 3,3 V, fabricante 0x68 / dispositivo 0x4018 |
| PSRAM | 8 MB embutida no encapsulamento (AP Memory, 3,3 V) |
| MAC | 28:84:85:88:4c:bc |
| Conexão USB usada | **USB nativa** do chip (USB Serial/JTAG, VID 0x303a, PID 0x1001), conector da esquerda |
| Porta serial (macOS) | `/dev/cu.usbmodem11201` (o número muda conforme a porta física) |
| Outra porta | Conector da direita: conversor USB-UART **WCH CH343** (VID 0x1a86, PID 0x55d3), ligado à UART0 |
| Método de gravação | USB Serial/JTAG com `usb_reset` |

PSRAM embutida de 8 MB com flash de 16 MB é compatível com um módulo
**ESP32-S3-WROOM-1-N16R8**, que usa PSRAM octal. **Isso não foi confirmado:**
para confirmar, leia a gravação na blindagem metálica do módulo. Se for N16R8,
os GPIO35, GPIO36 e GPIO37 ficam reservados para a PSRAM octal e não devem
ser usados em futuras conexões.

A placa de desenvolvimento exata (fabricante/modelo) não pode ser determinada
por software. O perfil `esp32-s3-devkitc-1` funciona porque o firmware não
depende de pinos específicos da placa.

### Tabela de partições

Antes da gravação, a placa tinha outra tabela (`app0` de 3 MB e `spiffs` em
0x310000). A gravação aplicou a tabela do projeto (`partitions.csv`, padrão
Arduino-ESP32 para 16 MB). A NVS fica no mesmo lugar nas duas tabelas
(0x9000, 20 KB) e não foi apagada. O conteúdo antigo da partição de dados não
é usado pelo firmware.

## 3. Configuração do PlatformIO

O arquivo `esp32/platformio.ini` agora tem dois ambientes:

| Ambiente | Uso | Serial | Reset de gravação | Wi-Fi |
|---|---|---|---|---|
| `esp32s3` (padrão) | Placa física | USB Serial/JTAG (`CDC_ON_BOOT=1`) | `usb_reset` | `include/wifi_secrets.h` |
| `meta3` | Wokwi | USB Serial/JTAG (`CDC_ON_BOOT=1`) | `usb_reset` | `Wokwi-GUEST` |

Os dois herdam de `base_para_projeto`, que não mudou: pioarduino
`55.03.30-2`, Arduino, `build_type = release`, 921600 baud de gravação,
115200 baud de monitor, LittleFS, `partitions.csv` e flash de 16 MB.

```ini
[env:esp32s3]
extends = base_para_projeto
build_src_filter = +<main.cpp>
build_flags =
    -DARDUINO_USB_CDC_ON_BOOT=1
    -DPAGER_PLACA_FISICA=1
    -Os
    -Wl,--gc-sections
monitor_filters = esp32_exception_decoder
```

O `before_reset = usb_reset` vem de `base_para_projeto`. Com `CDC_ON_BOOT=1`,
`Serial` sai pela USB nativa (GPIO19/20), que é o conector da esquerda.

PSRAM **não** foi habilitada porque o firmware não a usa. Se for necessária no
futuro (módulo N16R8), adicione `board_build.arduino.memory_type = qio_opi` e
`-DBOARD_HAS_PSRAM`.

### Bibliotecas

Somente as bibliotecas do core Arduino-ESP32 (incluídas na plataforma):
`WiFi`, `WebServer` e `Preferences`. Não há `lib_deps` e nenhuma dependência
foi atualizada.

### Se usar a porta do conversor CH343 (direita)

No ambiente `esp32s3`, troque para `-DARDUINO_USB_CDC_ON_BOOT=0` e adicione
`board_upload.before_reset = default_reset`. Sem isso, o log não sai
pelo CH343. A porta serial é outra (`/dev/cu.usbmodem5CE51934671` nos testes).

## 4. Mapeamento de GPIOs e conexões físicas

| Função | GPIO |
|---|---|
| USB nativa D-/D+ (log serial e gravação) | GPIO19 / GPIO20 (fixos do chip) |
| UART0 TX/RX (só se usar o conector CH343) | GPIO43 / GPIO44 |
| Periféricos externos | Nenhum |

**Nenhuma conexão física extra é necessária.** Basta um cabo USB de dados na
conector USB da esquerda (USB nativa). A placa é alimentada pelo próprio USB.

## 5. Wi-Fi (credenciais fora do Git)

1. Copie o modelo:
   ```bash
   cd esp32
   cp include/wifi_secrets.example.h include/wifi_secrets.h
   ```
2. Edite `include/wifi_secrets.h` com `WIFI_SSID` e `WIFI_PASSWORD` de uma rede
   **2,4 GHz** (WPA/WPA2-PSK). Redes só de 5 GHz e redes com portal cativo ou
   WPA2-Enterprise (como a eduroam) não funcionam.
3. Compile e grave novamente.

`include/wifi_secrets.h` está em `esp32/.gitignore`. Sem esse arquivo o build
gera um aviso e o firmware inicia sem Wi-Fi, com uma mensagem explicativa na serial.

Na placa física, o firmware espera até 20 s pela conexão (o mesmo tempo do
Wokwi). Depois disso, segue tentando em segundo plano e imprime
`Wi-Fi conectado. IP: ...` quando conecta ou reconecta.

## 6. Comandos

Execute dentro de `esp32/`. Use `pio` ou `../.venv-esp32/bin/pio`.

```bash
pio run -e esp32s3                       # 1. compilar
pio run -e esp32s3 -t upload             # 2. gravar (bootloader, partições, app)
pio device monitor -e esp32s3            # 5. monitor serial a 115200
```

Se houver mais de uma placa conectada, adicione
`--upload-port /dev/cu.usbmodemXXXX` (ou `--port` no monitor).

O upload **não** apaga a flash inteira e preserva a NVS. Evite `-t erase`:
ele apaga as configurações salvas.

### LittleFS (passos 3 e 4)

O firmware não lê arquivos do LittleFS, e o projeto não tem pasta `data/`.
Por isso a imagem não foi gerada nem gravada. A configuração continua pronta
para uso futuro. Se for criada uma pasta `esp32/data/`:

```bash
pio run -e esp32s3 -t buildfs            # 3. gerar imagem LittleFS a partir de data/
pio run -e esp32s3 -t uploadfs           # 4. gravar na partição spiffs (0xC90000, 3,4 MB)
```

`uploadfs` sobrescreve só a partição de dados, não a NVS.

### Wokwi

```bash
pio run -e meta3
```

Depois use **Wokwi: Start Simulator**. Nada mudou nesse fluxo, exceto que
agora `-e meta3` é obrigatório, porque o ambiente padrão passou a ser `esp32s3`.

## 7. Interface web

Com o Wi-Fi conectado, o monitor serial mostra:

```
Conectando ao Wi-Fi "minha-rede"....... conectado.
IP: 192.168.x.y
HTTP na porta 80. Acesse: http://192.168.x.y/
```

Abra esse endereço em um computador **na mesma rede**. As rotas são as mesmas
do Wokwi (veja o README). Exemplos:

```bash
curl -i http://192.168.x.y/status
curl -i -X POST -d "device_name=Pager-Teste-2&establishment_id=3" http://192.168.x.y/config
curl -i -X POST http://192.168.x.y/restart
```

## 8. Diagnóstico

| Sintoma | Causa provável / ação |
|---|---|
| Nenhuma porta `/dev/cu.usbmodem*` | Cabo só de carga; troque o cabo. Confira em Informações do Sistema → USB se aparece "USB JTAG/serial debug unit" (303a:1001). |
| `Failed to connect` / `No serial data received` | Segure **BOOT**, pressione e solte **RST** e solte **BOOT**; depois grave de novo. Feche o monitor serial antes de gravar. |
| Monitor só mostra `ESP-ROM...` e `entry 0x...` | Cabo no conector errado para o `CDC_ON_BOOT` gravado: com `=1`, use o da esquerda (USB nativa); com `=0`, o da direita (CH343). |
| Caracteres estranhos | O monitor não está em 115200 baud. |
| `Wi-Fi nao configurado` | Falta `include/wifi_secrets.h`. |
| `timeout (status 1)` | SSID não encontrado: rede 5 GHz, nome errado ou fora de alcance. |
| `timeout (status 4)` ou `6` | Senha incorreta ou autenticação rejeitada. |
| `ERR_ADDRESS_UNREACHABLE` só em um navegador (`curl` e Safari funcionam) | macOS bloqueou o navegador: ative-o em Ajustes → Privacidade e Segurança → Rede Local e reabra. |
| IP aparece, mas o navegador não abre | Computador em outra rede ou rede de convidados com isolamento de clientes. |
| Reinícios com backtrace | O filtro `esp32_exception_decoder` do monitor decodifica a pilha. Envie a saída. |
| `No such option '--ng'` no build | Aviso conhecido do relatório de tamanho da plataforma (veja o README). Não impede o build. |

## 9. Resultados dos testes (2026-11-18)

### Executados com sucesso na placa física

- Identificação do chip, flash e PSRAM com `esptool flash-id` (leitura).
- Leitura da tabela de partições anterior da placa (leitura).
- Gravação do ambiente `esp32s3` pelo CH343 e, depois, pela USB nativa (a
  configuração atual): bootloader, partições e aplicação; `Hash of data verified`.
- Boot após reset por RTS. Saída serial capturada:
  ```
  rst:0x1 (POWERON),boot:0x8 (SPI_FAST_FLASH_BOOT)
  IoT Pager - servidor de configuracoes
  NVS sem configuracao; usando valores padrao.
  Dispositivo carregado: ESP32-01
  Estabelecimento carregado: 1
  Wi-Fi nao configurado: crie include/wifi_secrets.h ...
  HTTP na porta 80. O IP sera exibido quando o Wi-Fi conectar.
  ```
  Confirma que o boot funciona, o `Serial` sai pela porta usada, a NVS abre
  corretamente e não há reinícios em loop.

- Regravação com `include/wifi_secrets.h` preenchido (rede `LabIoT`, 2,4 GHz):
  ```
  Conectando ao Wi-Fi "LabIoT"....... conectado.
  IP: 192.168.1.92
  HTTP na porta 80. Acesse: http://192.168.1.92/
  ```
  Confirma conexão Wi-Fi real, DHCP e impressão do IP. O IP pode mudar a cada conexão. Na USB nativa o resultado foi idêntico (`rst:0x15 USB_UART_CHIP_RESET`, mesmo IP).

### Verificações estáticas e de build

- `pio run -e esp32s3`: **SUCCESS**. RAM 13,6% (44.432 B) e flash 14,4%
  (940.495 B de 6,25 MB). O único aviso do código é o intencional sobre a falta
  de `wifi_secrets.h`.
- `pio run -e meta3` (Wokwi): **SUCCESS**. `firmware.merged.bin` foi gerado.
  O aviso de API de touch obsoleta vem do framework, não do projeto.
- Arquivos de credenciais ignorados pelo Git.

### Rotas HTTP e persistência (Mac e placa na `LabIoT`, USB nativa)

- `GET /status`: 200, `Wi-Fi: conectado`, valores padrão e cabeçalho `X-Uptime-Ms`.
- `GET /`: formulário com os valores atuais.
- `POST /config` com ID inválido (`abc`): **400**.
- `POST /config` com `Pager-Teste-2` e ID 3: **303**; `/status` mostra os novos valores.
- `POST /restart`: resposta recebida; após 12 s, `/status` voltou com
  `X-Uptime-Ms` ≈ 10 s (era 72 s) e os mesmos valores. **A NVS persistiu ao
  reiniciar por software.**

### Testes manuais no navegador (Safari, relatados pelo usuário)

- `/status` abre pelo IP da placa na rede `LabIoT`.
- Formulário de `/`: salvar nome e ID, e **Reiniciar ESP32** mantêm os valores.
- Desligar e ligar a placa (cabo USB) mantém os valores salvos na NVS.
- O Brave bloqueou o acesso até receber permissão em Ajustes do Sistema →
  Privacidade e Segurança → Rede Local (`ERR_ADDRESS_UNREACHABLE`). Veja o
  diagnóstico acima.

### Pendentes

- Simulação no Wokwi com o firmware alterado. O build passou, mas a simulação
  não foi executada nesta sessão.
