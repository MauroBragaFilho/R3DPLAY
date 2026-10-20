# R3D PLAY → PSP (branch `psp-stream`)

Streaming do PC para o **PSP** (Wi-Fi 802.11b, tela 480x272). É um sistema **separado** do Moonlight: outra porta, outro protocolo,
outro código (`src/psp/`), desligado por padrão. Não altera `nvhttp`, `rtsp`, `stream` nem `video`.
Protocolo e cliente: repositório `R3DCORE-PSP` (`docs/streaming-protocol.md`, `docs/integracao-r3dplay.md`).

## Estado (fase P1)

| fase | estado |
|---|---|
| P1 servidor UDP (HELLO/ACCEPT/REJECT/PING/STATS/BYE, entrada, lista de apps vazia) + quadro de teste JPEG | **feito**; testado com o cliente do PSP no PPSSPP |
| P2 captura do desktop + redução + JPEG | pendente |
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
    src/psp/psp_test_main.cpp -o build/psp_test/r3d_psp_test.exe -lws2_32 -lmswsock
build/psp_test/r3d_psp_test.exe --bind 127.0.0.1 --seconds 60      # use 0.0.0.0 para o PSP de verdade (aciona o aviso do firewall)
```

No repositório do PSP: `SERVER_EXE=<caminho do exe> bash scripts/test-stream.sh` roda o launcher no PPSSPP contra esse servidor
(o quadro de teste mostra de volta, acesos, os botões que o PSP enviou).

## Arquivos

`src/psp/protocol.h` (constantes/helpers do protocolo), `psp_server.{h,cpp}` (servidor UDP independente), `jpeg_encoder.{h,cpp}`
(+ `stb_image_write.h`, domínio público), `test_pattern.{h,cpp}`, `psp.{h,cpp}` (cola com config/log/desligamento),
`psp_test_main.cpp`. Pontos de contato com o resto do R3D PLAY: `cmake/compile_definitions/common.cmake`, `src/config.{h,cpp}`, `src/main.cpp`.
