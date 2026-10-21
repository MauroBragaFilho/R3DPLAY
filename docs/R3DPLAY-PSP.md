# R3D PLAY → PSP (branch `psp-stream`)

Streaming do PC para o **PSP** (Wi-Fi 802.11b, tela 480x272). É um sistema **separado** do Moonlight: outra porta, outro protocolo,
outro código (`src/psp/`), desligado por padrão. Não altera `nvhttp`, `rtsp`, `stream` nem `video`.
Protocolo e cliente: repositório `R3DCORE-PSP` (`docs/streaming-protocol.md`, `docs/integracao-r3dplay.md`).

## Estado (fases P1 a P6)

| fase | estado |
|---|---|
| P1 servidor UDP (HELLO/ACCEPT/REJECT/PING/STATS/BYE, entrada, lista de apps vazia) + quadro de teste JPEG | **feito**; testado com o cliente do PSP no PPSSPP |
| P2 captura do desktop + redução + JPEG | **feito**; testado isolado e com o PSP no PPSSPP (só números, sem gravar a imagem) |
| P3 áudio do sistema → ADPCM 24 kHz | **feito**; ADPCM idêntico ao Python byte a byte; PSP no PPSSPP decodifica (medidor de nível) |
| P4 entrada → controle virtual / mouse | **feito** (mapeamento testado; injeção real no Windows ainda não testada) |
| P5 lista de apps real + abrir/fechar app | **feito**; protocolo e fluxo testados isolados no PPSSPP; a execução real (`proc::proc.execute`) só compila, ainda não rodou |
| P6 aba PSP na janela, `/r3d/stats`, regra de firewall no instalador | **feito** (aba testada em pré-visualização com ponte simulada e 561 testes do painel; ainda não abri a janela real) |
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
    src/psp/capture_dxgi.cpp src/psp/adpcm.cpp src/psp/audio_wasapi.cpp src/psp/pad_mapper.cpp src/psp/psp_test_main.cpp \
    -o build/psp_test/r3d_psp_test.exe -lws2_32 -lmswsock -ld3d11 -ldxgi -luuid -lole32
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

## Áudio (P3)

`audio_wasapi.{h,cpp}`: **WASAPI loopback próprio** do dispositivo de saída padrão (não pendura no `audio.cpp` do Moonlight, para o PSP
continuar independente e funcionar sem sessão Moonlight). Converte float/PCM 16/24/32 → estéreo 24 kHz (interpolação linear) →
**IMA-ADPCM 4 bits** em blocos de 20 ms (`adpcm.{h,cpp}`, 488 bytes por bloco, ~195 kbps). O loopback não entrega nada com o sistema mudo,
então a thread tem relógio próprio de 20 ms (preenche silêncio e descarta acúmulo >200 ms). O servidor só envia áudio se o PSP pediu
(bit0 do HELLO) e se há fonte.

Verificado: `--adpcm-vector` (bloco do C++ = bloco do `tools/stream_server.py`, byte a byte; SNR de ida e volta 22,7 dB numa senoide);
`--bench-audio 5` (loopback 48000 Hz, 2 canais, float32; ~50 blocos/s; só números); `scripts/test-audio.sh` no repositório do PSP
(tom de teste: ~50 pacotes/s enviados e o medidor de nível do HUD do PSP acende só nos trechos com som).
Não verificado: qualidade/latência de áudio no PSP real, troca do dispositivo de saída padrão durante a transmissão, ganho (sem controle de volume).

## Entrada (P4)

Os botões do PSP viram um **controle Xbox virtual** pela camada de entrada que o R3D PLAY já usa para o Moonlight (`platf::alloc_gamepad` /
`gamepad_update`, driver ViGEm) — nada de driver novo. O módulo usa o **último slot** (15) para não colidir com os do Moonlight.

| PSP | PC |
|---|---|
| Cruz / Círculo / Quadrado / Triângulo | A / B / X / Y |
| L / R | LB / RB |
| Start | START |
| Select (toque rápido) | BACK |
| direcional / analógico | direcional / analógico esquerdo (zona morta 12%) |
| **Select segurado**: L / R | gatilhos LT / RT |
| **Select segurado**: direcional | analógico **direito** (câmera) |
| **Select+Start** (toque < 0,7 s) | alterna o **modo mouse** (segurar ≥ 0,8 s é o atalho de sair, no PSP) |

Modo mouse: analógico = ponteiro (curva quadrática), Cruz = clique esquerdo, Círculo = direito, Quadrado = meio, ↑/↓ = rolagem.
O PSP não tem vibração (a fila de retorno do ViGEm é ignorada). A lógica é pura (`pad_mapper.{h,cpp}`) e a cola (`psp.cpp`) aplica o resultado.

Verificado: `r3d_psp_test --pad-selftest` (15 cenários: mapeamento, zona morta, BACK em toque, modificador Select, modo mouse, atalho de sair)
e o PSP no PPSSPP apertando botões reais (`--log-pad` mostra os campos Xbox: Cruz→0x1000, L+↑→0x0101, Select+L+R+↑→LT/RT/analógico direito,
toque em Select→BACK, Select+Start→modo mouse, Cruz→clique). **Não testado:** a injeção real no Windows (precisa do serviço com
`psp_stream = enabled` e do driver ViGEm; compila, mas nunca rodou aqui) e o analógico real do PSP (o teste usou só botões).

## Apps/jogos (P5)

A lista que o PSP vê é a **mesma do Moonlight** (`proc::proc.get_apps()`), sem as entradas técnicas (Remote Input, Terminate, Virtual Display).
O id enviado é o **`id` numérico do app no R3D PLAY** (32 bits; estável se a lista for editada). Ao receber um HELLO com `app_id` > 0,
o servidor inicia o app pelo mesmo caminho do Moonlight (`proc::proc.execute`) com uma sessão de lançamento sintética (sem RTSP nem
criptografia; resolução = a da tela principal, para não alterar a tela; o som continua no PC). O PSP **nunca envia comandos**, só o id.

- App já em execução com o mesmo id (ex.: aberto pelo Moonlight): só transmite e **não** o fecha ao sair.
- Outro app em execução: `REJECT 3` ("outro app está em execução no PC").  Id desconhecido: `REJECT 4`.  Falha ao iniciar: `REJECT 5`.
- Ao fim da sessão (BYE, sem sinal por 5 s ou Select+Start), **só o app aberto pelo PSP** é fechado (`proc::proc.terminate()` fora da thread do servidor).
- Apps configurados com "tela virtual" criam a tela virtual como no Moonlight; a captura do PSP acompanha a nova tela principal
  (a duplicação reabre sozinha quando a tela muda).

Verificado (PPSSPP + servidor de teste em C++ com apps falsos): lista com acentos e ids de 32 bits (inclusive > 2^31), recusa "ocupado"
mostrada no PSP, abertura do app pedido e "fechamento" ao sair (`scripts/test-apps-launch.sh` no repositório do PSP).
**Não testado:** `proc::proc.execute/terminate` de verdade (precisa do serviço rodando), tela virtual + captura DXGI trocando de saída,
apps que demoram a abrir (o PSP espera até 12 s pela resposta do HELLO).

## Arquivos

`src/psp/protocol.h` (constantes/helpers do protocolo), `psp_server.{h,cpp}` (servidor UDP independente), `jpeg_encoder.{h,cpp}`
(+ `stb_image_write.h`, domínio público), `test_pattern.{h,cpp}`, `psp.{h,cpp}` (cola com config/log/desligamento),
`capture_dxgi.{h,cpp}` e `audio_wasapi.{h,cpp}` (só Windows), `adpcm.{h,cpp}`, `pad_mapper.{h,cpp}`, `psp_test_main.cpp`. Pontos de contato com o resto do R3D PLAY: `cmake/compile_definitions/common.cmake`, `src/config.{h,cpp}`, `src/main.cpp`.

## Aba PSP, estado ao vivo e firewall (P6)

- **Janela R3D PLAY › aba PSP** (`ui/js/views/psp.js`, lógica pura em `ui/js/lib/psp.js`, 9 testes em `dev/tests/psp-model.test.mjs`): liga/desliga
  (`psp_stream`), porta (`psp_port`, recusa a faixa do Moonlight), PIN (`psp_pin`), limite de qualidade (`psp_max_kbps`), "Salvar" e "Salvar e reiniciar"
  (as chaves só valem após reiniciar), os IPs do PC para digitar no PSP e o **estado ao vivo** (aguardando, conectado, fps/kbps/perda/atraso/áudio).
  As chaves `psp_*` não aparecem na aba Configurações (passam intactas por ela). Pré-visualização sem servidor: `dev/psp-preview.html`
  (servir `tools/ApolloConfig` com `python -m http.server` e abrir `#off|#pending|#wait|#live|#warn`).
- **`GET /r3d/stats`** ganhou o campo `psp` (`enabled, listening, port, connected, client, w, h, fps, sent_fps, sent_kbps, target_kbps, psp_fps,
  loss_permille, rtt_ms, audio, buttons`); **nunca** inclui o PIN. Mesma regra de `share_library` (403 se desligado).
- **Firewall:** `add-firewall-rule.bat`/`delete-firewall-rule.bat` (rodados pelo instalador NSIS) criam/removem a regra **"R3D PLAY PSP"** (entrada, UDP 48100,
  só rede privada, para o `sunshine.exe`). Observação: a regra geral "Apollo" já libera o UDP do `sunshine.exe` em qualquer porta, então a nova é uma
  restrição documentada para a porta padrão, não uma abertura nova; se mudar `psp_port`, a regra geral continua valendo.
- **Não testado:** a aba dentro da janela real (WebView2) e o `psp` no `/r3d/stats` do serviço rodando (só compila); o instalador não foi gerado.

## Revisão crítica de segurança e robustez (antes do teste no aparelho)

Revisão de todo o código novo (PSP + R3D PLAY). Corrigido e testado (561 testes do painel + 11 do modelo PSP, `r3d_psp_test --pad-selftest/--adpcm-vector`, PPSSPP: stream, áudio, apps, abrir/fechar app, tour da UI, `sunshine.exe` em `psp_only` com XInput real e `scripts/test-security.py` no repositório do PSP):

- **Protocolo (v1.1):** token de sessão aleatório no ACCEPT (RtlGenRandom), exigido em INPUT/STATS/PING/BYE; VIDEO/AUDIO só depois do primeiro pacote com o token (sem reflexão/sequestro por IP forjado);
  APPS exige o PIN e só responde com ≤ o tamanho do pedido (pedido preenchido a 1100 bytes); 5 PINs errados bloqueiam o IP por 30 s; limite de taxa de HELLO/APPS; log limitado; INPUT atrasado descartado; sem INPUT por 400 ms = entrada neutra.
- **Servidor C++:** `psp_pin`/`psp_bind` inválidos desligam o PSP (falha fechada) em vez de abrir; aviso quando escuta fora de 127.0.0.1 sem PIN; recusa 5 com espera de 3 s após falha de abertura; app aberto pelo PSP só é fechado se ainda for o mesmo e não houver sessão Moonlight (thread com `join`, sem `detach`); `/r3d/stats` sem botões e sem a porta do cliente;
  captura com recuo de 5 s e quadro de teste em vez de repetir a abertura a cada quadro, recria o dispositivo D3D11 após GPU removida; áudio reabre o dispositivo padrão ao trocar/remover, valida o formato e protege contra NaN; `psp_only` encerra se o servidor não subir.
- **Cliente PSP:** cancelamento durante o Wi-Fi, thread de rede não fica órfã (força o término), só aceita pacotes do IP:porta do PC, valida dimensões/fragmentos/SOI do JPEG e descarta quadro inválido, leitura consistente do quadro publicado, só a thread de áudio mexe no índice de leitura, ressincronização do áudio; cache/estado gravados de forma atômica (arquivo `.tmp` + troca), offsets de capas lidos do arquivo real, validação do cache, ISO/CSO/SFO/UTF-8 com limites checados, lista de apps do PC adiada durante a varredura.
- **Painel:** faixas de portas do Moonlight tratadas como duas faixas (não o casco), aba sem vazar `setInterval`, leitura de estado sem empilhar, estado "indisponível" honesto (não afirma "reinicie" quando o `/r3d/stats` dá 403), porta diferente da em execução = "falta reiniciar", edição bloqueada se a configuração não carregou.
- **Scripts:** os `kill` dos testes só atingem processos pelo nome/caminho do teste e nunca o próprio PowerShell; `psp-teste.ps1` sorteia um PIN fora de `-Local`; `build-toolchain.sh` não altera mais o `~/.gitconfig`; `win-capture.ps1` sempre desfaz o "sempre no topo".

**Conscientemente não alterado / pendente:** `to_bool` do Sunshine (herdado: `Enabled` com maiúscula vale desligado — falha segura); a regra "R3D PLAY PSP" do firewall continua redundante com a regra geral do `sunshine.exe`; áudio com mais de 2 canais usa só os dois primeiros (sem downmix) e a decimação 48→24 kHz é linear (leve aliasing); limite de 1024 jogos no estado/candidatos; downloads do toolchain sem verificação de hash; o tráfego continua **sem criptografia** (o token impede forja, não escuta); `proc::get_apps()` pode ser recarregada por outra thread durante o `execute` (a cópia do contexto reduz, não elimina a janela).
**Não verificado por mim:** PSP real (Wi-Fi 802.11b, analógico), instalador, aba na janela WebView2 real e `psp` no `/r3d/stats` do serviço instalado, abertura de apps no ambiente do usuário (o sandbox bloqueia o `CREATE_BREAKAWAY_FROM_JOB`).

## Teste isolado no PSP de verdade

`scripts/psp-teste.ps1` roda o `sunshine.exe` da branch com `psp_only = enabled` (sem Moonlight, NVIDIA, `display_device` nem tela virtual), com configuração e apps
de teste em `%LOCALAPPDATA%\R3DPLAY-PSP-teste`, sem tocar no serviço instalado. Roteiro completo e o que observar em cada fase: `R3DCORE-PSP/docs/TESTE-NO-APARELHO.md`.
Opções novas de configuração: `psp_only` (teste isolado) e `psp_bind` (endereço de escuta; `127.0.0.1` para testes locais).
