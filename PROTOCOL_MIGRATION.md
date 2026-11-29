# Migração coordenada do protocolo do pager

A revisão com prazo do backend começa em `c2dd251` e permanece na FBR. Não mudou a porta, o tamanho, o CRC, o nonce ou a numeração formal do v2.

| Downlink | v1 | v2 original `8dc6d32` | v2 com prazo `c2dd251` / FBR |
|---|---|---|---|
| Cabeçalho e tamanho | `01`, 13 B | `20`–`23`, 33 B | `20`–`24`, 33 B |
| Chamada | Sem timestamp do servidor ou nonce | Byte 21 = `FF`, 26–27 contêm idade. Firmware assume 300 s | Byte 21 em `80`–`83` e duração distribuída entre byte 21 e 26–27 |
| Não chamada | Outra codificação | Bytes 26–27 = zero | Os estados 0, 2 e 3 continuam compatíveis. O estado 4 de conflito é novo |
| Sessão | Sem nonce | Nonce por presença, horário Unix e ordem estrita | Igual ao v2 original |

O decoder FBR rejeita chamada de `8dc6d32` mesmo com CRC válido. O decoder de `8dc6d32` exige `FF` fora de fila e rejeita chamada nova. Um estado novo de conflito também é rejeitado pelo decoder antigo. A porta, o comprimento e o CRC sozinhos não distinguem as chamadas. Em um conjunto misto, a fila pode parecer ativa mas uma chamada válida pode ser descartada. Use versões coordenadas. [Layout e vetores](PROTOCOL.md)

1. Suspenda o publicador do pager (`disabled`) e aguarde as chamadas em andamento. Confirme com a equipe a propriedade da fila no TTN antes de limpar qualquer downlink pendente. Evite executar publicadores antigos e novos em paralelo.
2. Identifique a Flash e atualize os firmwares dos dispositivos de teste. Instale Flask/codec e o fluxo Node-RED da mesma revisão. Inicie em dry-run e valide FPort 10, presença de 14 B, snapshot de 33 B, nonce e prazos de 120/300 s.
3. Confirme região, DR mínimo, RX2, classe C e capacidade efetiva no modem/TTN. Habilite a operação e verifique primeiro um pager. Atualize as demais unidades após confirmar recepção e expiração.

Para rollback, comece novamente suspendendo o publicador. Restaure Flask, Node-RED, firmware e configuração de prazo como conjunto coerente, confirme a sessão nova e só então autorize publicação. A equipe precisa autorizar qualquer ação na fila do TTN. A imagem pronta de `c2dd251` usava partições de 16 MiB. Para rollback lógico em uma placa de 8 MiB, mantenha a tabela e a proteção de 8 MiB, compile código compatível e repita a aceitação. Preserve NVS e verifique dados e seleção de boot antes de retomar a fila. [Identificação de Flash](BENCH_QUICKSTART.md)
