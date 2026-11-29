# Orçamento de memória do pager

## Plataforma e evidência

Os dois ambientes usam `esp32-s3-devkitc-1`, ESP32-S3 de 240 MHz, Arduino 3.3.0/ESP-IDF 5.5 e USB CDC nativo. O manifesto da placa descreve a variante N8 (8 MiB, sem PSRAM). O projeto sobrescreve a imagem para 16 MiB QIO e usa `esp32/partitions.csv` com dois slots de aplicativo de 0x640000 bytes, além de NVS, OTA e dados. O chip ESP32-S3 possui 512 KiB de SRAM on-chip. O relatório do PlatformIO usa 327.680 B para a métrica estática de DRAM do aplicativo. Nenhum desses números é o heap disponível em execução. [ESP32-S3 e memória](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/system/mem_alloc.html)

O relatório histórico da migração descreve uma unidade de 16 MiB de Flash e PSRAM física, mas a unidade e a placa do pager final ainda precisam ser identificadas. A imagem de 16 MiB destina-se a placas com capacidade física compatível. Uma N8 pode usar os GPIOs que estejam disponíveis na revisão, porém exige um perfil de partições compatível antes da gravação. `meta3` usa o build combinado para Wokwi e permite sinal de motor e URL de teste. `esp32s3` usa perfil físico com motor desligado por padrão e configura Wi-Fi pelo SoftAP ou pela rede local. A aplicação funciona sem PSRAM inicializada e não define `BOARD_HAS_PSRAM` nem pede buffers SPIRAM.

## Comparação de build

| Ambiente | RAM estática ref. 8dc6d32 | RAM atual | Flash ref. | Flash atual | Margem do slot atual |
|---|---:|---:|---:|---:|---:|
| esp32s3 | 52.072 B | 52.560 B | 1.243.835 B | 1.229.943 B | 5.323.657 B |
| meta3 | 52.072 B | 52.560 B | 1.243.363 B | 1.229.491 B | 5.324.109 B |

O slot é 6.553.600 B. A Flash fica em torno de 18,8%, dentro da meta de 80%. A RAM estática cresce principalmente com 276 B de QR e buffers/telemetria pequenos. A checagem de tamanho da partição terminou nos dois builds. O relatório auxiliar `esp-idf-size --ng` do pioarduino emite aviso de incompatibilidade com a versão dessa ferramenta. O ELF, o mapa e o comando de tamanho da toolchain forneceram os valores e a comparação independentes.

## Onde a memória é usada

| Recurso | Custo medido ou limite |
|---|---|
| Instância GxEPD2 | 4.864 B estáticos no ELF, com buffer de imagem de 4.736 B (296 × 128 ÷ 8). Mantém a atualização parcial com a biblioteca usada |
| U8g2 e fontes | Os símbolos das seis fontes restantes somam 52.629 B na Flash. O refinamento reutilizou a fonte de 18 pt e desenhou o relógio com primitivas, retirando 22.843 B em duas fontes |
| QRCodeGFX | Dois buffers fixos de 138 B. Versão máxima 4, correção média e URL de até 60 bytes |
| UART e Serial USB | Linha de 160 B em cada entrada, quadro binário provisório de 64 B e limite de 192 bytes por iteração. A UART tem buffers adicionais geridos pelo core/driver |
| HTTP Arduino | 2.048 B de cabeçalho e 1.152 B de corpo por conexão. A pré-leitura usa buffer de stack de 2 KiB e sai antes da análise do servidor. O parser ainda aloca strings e argumentos com entrada limitada. A página e os campos permanecem limitados |
| Configuração e NVS | Um buffer de 341 B para configuração e 97 B para Station durante a leitura. Os campos limitados usam `String` onde beneficia legibilidade e escaping |
| Tarefas | Display com 5.120 B de stack alocada no heap, tarefa de saídas com 3.072 B e pilha `loopTask` do Arduino. O display tem mailbox de uma posição, com overhead de FreeRTOS. Estas alocações não aparecem no total estático do PlatformIO |
| Wi-Fi/FreeRTOS/LwIP | Heap gerido pelas bibliotecas, incluindo buffers em SoftAP/STA, HTTP e NTP. `g_cnxMgr` (3.880 B) e `port_IntStack` (4.192 B) aparecem entre os maiores símbolos estáticos. TLS MQTT reside no Node-RED |
| JSON | Flask e Node-RED processam JSON. Nenhuma dependência ArduinoJson ligada no firmware |

A comparação foi feita com `xtensa-esp32s3-elf-size -A` e `xtensa-esp32s3-elf-nm -S --size-sort -C` nos ELFs da baseline e do build atual, além dos mapas em `esp32/.pio/build/<ambiente>/firmware.map`. `.flash.text` é maior que `.flash.rodata`, com framework, Wi-Fi/LwIP, C/C++, USB e aplicação. A economia em fontes e custos adicionais de código explicam o recuo líquido na Flash. As seções `.dram0.data` e `.dram0.bss` compõem o número estático do PlatformIO. IRAM, reservas do sistema e heap em execução exigem leitura separada.

## Medição em execução e critérios

Execute `mem` ou acesse `/resources` no modo Wi-Fi. Use `mem on` para coleta a cada minuto. O ESP informa Flash em uso pelo perfil, Flash física detectada, partição corrente, CPU, PSRAM inicializada, capacidade e memória PSRAM livre. Se não estiver inicializada, tamanho zero significa que a aplicação não dispõe dessa memória. Não comprova a ausência de chip.

`heap8_*` usa capacidade de endereçamento por byte. `interno_*` restringe para RAM interna endereçável por byte e inclui total, livre atual e mínimo registrado desde o boot. `bloco_max` é o maior bloco contíguo dessa classe. `stack_loop`, `stack_tela` e `stack_saidas` informam a margem mínima de stack em bytes reportada pelo port ESP-IDF. Nas tarefas opcionais, zero também pode indicar falha de criação. [Medição de stack no ESP-IDF](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-guides/performance/ram-usage.html)

A meta é ter 64 KiB internos no pior modo, maior bloco suficiente para alocações como stacks e buffers do Wi-Fi, margem inicial de 1 KiB em cada tarefa da aplicação e ausência de quedas progressivas. Faça medições equivalentes após boot, SoftAP, Station, leitura de páginas, QR/render e rádio, e repita após alternar modo. O firmware encerra HTTP, SoftAP/STA e SNTP ao entrar em LoRa. Uma leitura estática não prova que o heap do Wi-Fi foi devolvido ou que a meta é atingida. As medidas físicas e o ensaio de 24 h estão pendentes. [Roteiro físico](HARDWARE_ACCEPTANCE.md)
