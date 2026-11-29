# Orçamento de memória do pager

## Plataforma e evidência

Os ambientes usam ESP32-S3 de 240 MHz, Arduino 3.3.0/ESP-IDF 5.5 e USB CDC nativo. Os perfis físicos usam a mesma configuração de periféricos e diferem em imagem e layout. O alias `esp32s3` e `meta3` conservam 16 MiB. O manifesto genérico DevKitC-1 é N8, e a unidade física precisa ser verificada pelo `flash-id`. O chip tem 512 KiB de SRAM on-chip e o PlatformIO usa 327.680 B como referência de DRAM estática. Nenhum desses números representa heap disponível em execução. [ESP32-S3 e memória](https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/system/mem_alloc.html)

Os cabeçalhos de bootloader inspecionados por esptool indicaram 8 ou 16 MiB segundo o ambiente, 80 MHz e DIO. O firmware não depende de PSRAM. Não define `BOARD_HAS_PSRAM` nem exige buffers SPIRAM. O perfil físico mantém motor desabilitado. `meta3` habilita apenas o sinal simulado, a URL de teste e a sessão local de diagnóstico Wokwi.

## Comparação de build

Baseline `c2dd251` com 52.560 B de RAM estática em ambos os ambientes anteriores. O tamanho anterior de `esp32s3` é a referência comum para os dois perfis físicos.

| Ambiente | RAM estática | Flash anterior → atual | Slot de aplicativo | Ocupação | Margem |
|---|---:|---:|---:|---:|---:|
| `esp32s3_8mb` | 52.568 B | 1.229.943 → 1.230.659 B | 3.342.336 B | 36,8% | 2.111.677 B |
| `esp32s3_16mb` | 52.568 B | 1.229.943 → 1.230.659 B | 6.553.600 B | 18,8% | 5.322.941 B |
| `esp32s3` | 52.568 B | 1.229.943 → 1.230.659 B | 6.553.600 B | 18,8% | 5.322.941 B |
| `meta3` | 52.568 B | 1.229.491 → 1.230.779 B | 6.553.600 B | 18,8% | 5.322.821 B |

A ocupação permanece abaixo da meta de 80%. O relatório auxiliar `esp-idf-size --ng` pode emitir aviso de incompatibilidade. O build, o artefato final e a checagem principal terminaram nos quatro ambientes. Consulte [relatório FBR](FINAL_BENCH_READINESS_REPORT.md) para a discriminação de evidências físicas e emuladas.

## Onde a memória é usada

| Recurso | Custo medido ou limite |
|---|---|
| Instância GxEPD2 | 4.864 B estáticos no ELF, com buffer de imagem de 4.736 B (296 × 128 ÷ 8). Mantém a atualização parcial com a biblioteca usada |
| U8g2 e fontes | Os símbolos das seis fontes restantes somam 52.629 B na Flash. O refinamento reutilizou a fonte de 18 pt e desenhou o relógio com primitivas, retirando 22.843 B em duas fontes |
| QRCodeGFX | Dois buffers fixos de 138 B. Versão máxima 4, correção média e URL de até 60 bytes |
| UART e Serial USB | Linha de 160 B em cada entrada, quadro binário provisório de 64 B e limite de 192 bytes por iteração. A UART tem buffers adicionais geridos pelo core/driver |
| HTTP Arduino | 2.048 B de cabeçalho e 1.152 B de corpo por conexão. Uma janela de até 3.200 B de heap é alocada por cliente aceito, liberada no fechamento. O parser recebe somente o corpo declarado e termina com a janela de entrada de 2 s no servidor. Permanecem alocações limitadas de argumentos, buffers do Arduino e página HTML. A página e os campos permanecem limitados |
| Configuração e NVS | Um buffer de 341 B para configuração e 97 B para Station durante a leitura. Os campos limitados usam `String` onde beneficia legibilidade e escaping |
| Tarefas | Display com 5.120 B de stack alocada no heap, tarefa de saídas com 3.072 B e pilha `loopTask` do Arduino. O display tem mailbox de uma posição, com overhead de FreeRTOS. Estas alocações não aparecem no total estático do PlatformIO |
| Wi-Fi/FreeRTOS/LwIP | Heap gerido pelas bibliotecas, incluindo buffers em SoftAP/STA, HTTP e NTP. `g_cnxMgr` (3.880 B) e `port_IntStack` (4.192 B) aparecem entre os maiores símbolos estáticos. TLS MQTT reside no Node-RED |
| JSON | Flask e Node-RED processam JSON. Nenhuma dependência ArduinoJson ligada no firmware |

A comparação foi feita com `xtensa-esp32s3-elf-size -A` e `xtensa-esp32s3-elf-nm -S --size-sort -C` nos ELFs da baseline e do build atual, além dos mapas em `esp32/.pio/build/<ambiente>/firmware.map`. `.flash.text` é maior que `.flash.rodata`, com framework, Wi-Fi/LwIP, C/C++, USB e aplicação. A economia em fontes e custos adicionais de código explicam o recuo líquido na Flash. As seções `.dram0.data` e `.dram0.bss` compõem o número estático do PlatformIO. IRAM, reservas do sistema e heap em execução exigem leitura separada.

## Medição em execução e critérios

Execute `mem` ou acesse `/resources` no modo Wi-Fi. Use `mem on` para coleta a cada minuto. O ESP informa Flash em uso pelo perfil, Flash física detectada, partição corrente, CPU, PSRAM inicializada, capacidade e memória PSRAM livre. Se não estiver inicializada, tamanho zero significa que a aplicação não dispõe dessa memória. Não comprova a ausência de chip.

`heap8_*` usa capacidade de endereçamento por byte. `interno_*` restringe para RAM interna endereçável por byte e inclui total, livre atual e mínimo registrado desde o boot. `bloco_max` é o maior bloco contíguo dessa classe. `stack_loop`, `stack_tela` e `stack_saidas` informam a margem mínima de stack em bytes reportada pelo port ESP-IDF. Nas tarefas opcionais, zero também pode indicar falha de criação. [Medição de stack no ESP-IDF](https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-guides/performance/ram-usage.html)

A meta é ter 64 KiB internos no pior modo, maior bloco suficiente para alocações como stacks e buffers do Wi-Fi, margem inicial de 1 KiB em cada tarefa da aplicação e ausência de quedas progressivas. Faça medições equivalentes após boot, SoftAP, Station, leitura de páginas, QR/render e rádio, e repita após alternar modo. O firmware encerra HTTP, SoftAP/STA e SNTP ao entrar em LoRa. Uma leitura estática não prova que o heap do Wi-Fi foi devolvido ou que a meta é atingida. As medidas físicas e o ensaio de 24 h estão pendentes. [Roteiro físico](HARDWARE_ACCEPTANCE.md)
