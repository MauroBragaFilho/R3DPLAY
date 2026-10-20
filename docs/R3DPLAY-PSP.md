# R3D PLAY → PSP (branch `psp-stream`)

Streaming do PC para o **PSP** (Wi-Fi 802.11b, tela 480x272). É um sistema **separado** do Moonlight: outra porta, outro protocolo,
outro código (`src/psp/`), desligado por padrão. Não altera `nvhttp`, `rtsp`, `stream` nem `video`.
Protocolo e cliente: repositório `R3DCORE-PSP` (`docs/streaming-protocol.md`, `docs/integracao-r3dplay.md`).

## Estado (fases P1 e P2)

| fase | estado |
|---|---|
| P1 servidor UDP (HELLO/ACCEPT/REJECT/PING/STATS/BYE, entrada, lista de apps vazia) + quadro de teste JPEG | **feito**; testado com o cliente do PSP no PPSSPP |
| P2 captura do desktop + redução + JPEG | **feito**; testado isolado e com o PSP no PPSSPP (só números, sem gravar a imagem) |
| P3 áudio ADPCM (tap do WASAPI) | pendente |
| P4 entrada → controle virtual | pendente |
| P5 lista de apps real + abrir/fechar app | pendente |
| P6 aba PSP na janela, `/r3d/stats`, regra de firewall no instalador | pendente |
| P7 captura compartilhada com o Moonlight | pendente |

## Configuração (`sunshine.conf`)

| chave | padrão | |
|---|---|---|
| `psp_stream` | `disabled` | liga o servidor do PSP (precisa reiniciar o serviço) |
| `psp_port` | `48100` | porta **UDP** (47989 é a HTTP do R3D PLAY) |
| `psp_pin` | `0000` | 4 dígitos; `0000` aceita qualquer PIN |
| `psp_max_kbps` | `3000` | teto de bitrate, mesmo que o PSP peça mais |

Libere a porta UDP no firewall do Windows (a regra automática virá com o instalador, fase P6). O PIN trafega em claro: use só em rede de casa.

## Teste sem o serviço instalado

O servidor não depende do Sunshine, então é compilado e testado isolado (não mexe no serviço em execução):

```bash
# MSYS2 UCRT64, na raiz do repositório
g++ -std=c++20 -O2 -static -Isrc/psp src/psp/psp_server.cpp src/psp/jpeg_encoder.cpp src/psp/test_pattern.cpp \
    src/psp/capture_dxgi.cpp src/psp/psp_test_main.cpp -o build/psp_test/r3d_psp_test.exe -lws2_32 -lmswsock -ld3d11 -ldxgi -luuid
build/psp_test/r3d_psp_test.exe --bind 127.0.0.1 --seconds 60   # --source desktop para capturar a tela      # use 0.0.0.0 para o PSP de verdade (aciona o aviso do firewall)
```

No repositório do PSP: `SERVER_EXE=<caminho do exe> bash scripts/test-stream.sh` roda o launcher no PPSSPP contra esse servidor
(o quadro de teste mostra de volta, acesos, os botões que o PSP enviou).

## Captura (P2)

`capture_dxgi.{h,cpp}`: DXGI Desktop Duplication da **tela principal**, independente da captura do Moonlight. O quadro é copiado
para uma textura com cadeia de mipmaps e reduzido **na GPU** (`GenerateMips`); só o mip que ainda é maior que o do PSP volta à CPU
(em 1080p, o mip 2 = 480x270) e um bilinear leva ao tamanho exato. A seta do mouse é desenhada à parte (a duplicação não a inclui).
Sem mudança na tela, o último quadro é reenviado (o PSP não vê "sem sinal"). Se a captura não abrir (sessão sem acesso à tela),
o serviço cai no quadro de teste e registra um aviso.

Medido neste PC (i5-11300H, tela 1080p, `r3d_psp_test --bench 150`): cópia+mips na GPU ~1,2 ms, leitura+redução na CPU ~4,9 ms,
JPEG ~3,2 ms (~12,9 KB/quadro a q=50), ~34 fps com espera por quadro novo. Com o PSP no PPSSPP (`--source desktop`): 30 fps enviados,
quadros decodificados pelo PSP acompanhando o servidor, perda 0%.
Limites da v1: tela principal apenas; uma sessão por vez; no piso de qualidade (q=20) o bitrate pode passar do pedido em telas
muito detalhadas; não captura a tela segura do UAC (volta a capturar sozinha depois).

Teste: `r3d_psp_test.exe --bench 150` (só números) ou `--source desktop --bind 127.0.0.1` (com o PSP/PPSSPP).

## Arquivos

`src/psp/protocol.h` (constantes/helpers do protocolo), `psp_server.{h,cpp}` (servidor UDP independente), `jpeg_encoder.{h,cpp}`
(+ `stb_image_write.h`, domínio público), `test_pattern.{h,cpp}`, `psp.{h,cpp}` (cola com config/log/desligamento),
`capture_dxgi.{h,cpp}` (só Windows), `psp_test_main.cpp`. Pontos de contato com o resto do R3D PLAY: `cmake/compile_definitions/common.cmake`, `src/config.{h,cpp}`, `src/main.cpp`.
