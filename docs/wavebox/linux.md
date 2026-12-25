# wavebox-x32: a GP-150 como processo na wavebox

Código: `src/platform/linux/` (armhf), painel em `wavebox/panel/` (cópia do wt32-sc01-waveod, env `cabo`).

## Montar e testar no PC

    tools/wavebox/fxprobe/nambench.sh <linux-gp150/scripts/namhost>   # fontes e objetos do NAM em .local/nam
    tools/wavebox/build.sh                                            # .local/box/wavebox-x32
    tools/wavebox/test.sh                                             # qemu + pedal.c do painel por um pty
    tools/wavebox/test.sh tools/wavebox/switch.test                     # trocas seguidas com e sem NAM
    (cd wavebox/panel && pio run -e cabo)

`.local/probe` (library.bin, cabs.bin) vem de `fxprobe/make_ref.py`: firmware de fábrica, não redistribuir.

## Rodar na box

    wavebox-x32 --data DIR --store ARQUIVO --nam DIR --tty /dev/ttyUSB0

Padrões: `--card GP150 --in 2 --out 1,2 --periods 3 --out-gain 0.3 --cpu 3 --rt 80`. Cada `DIR/x.nam` vira um
modelo do bloco AMP (só o A2 Lite), com Gain e Volume.

**Acesso à box em desenvolvimento:** a box pode estar ligada na **ethernet** (cabo), não no Wi-Fi. Use o IP dela na rede
cabeada com `root@IP` nos scripts (`install-box.sh root@IP`, `kernel/try.sh root@IP`, `native/measure.sh root@IP`), com a
chave ssh do PC. Sem alias de ssh no repositório: o IP muda conforme o roteador, então confira antes de instalar.

## Provado no PC (qemu, sem placa de som)

- O protocolo de ponta a ponta com o `pedal.c` do painel: ler preset e lista, ligar bloco, carregar NAM, mexer
  parâmetro, salvar, reiniciar o processo e ler de volta.
- 50 trocas entre preset com NAM e sem. Antes de `audio_sync()` caía na primeira (bloco liberado com o áudio
  dentro dele).
- O painel compila com o transporte pelo cabo.

## Medido na box (kernel 6.18.55-meson64-compat, placa GP150, 2026-12-16)

`tools/wavebox/run-box.sh` para os serviços de áudio, roda o `panelcli` (o `pedal.c` do painel) contra o `wavebox-x32`
e religa os serviços. Scripts: `box.test` (~2 min com 20 trocas) e `save.test` (30 gravações).

- Preset "Clean amp" com NAM lite (MasterOF): bloco normal ~0,5 ms, pior 574 us de 1333; 0 xruns.
- Antes de `PR_SET_THP_DISABLE` havia um bloco de 5 ms (1 xrun) uns 10 s depois do início: CPU 555 us, 1 falta de
  página. A box tem huge pages em `always`; a atribuição ao `khugepaged` é inferência, o efeito da correção foi medido.

## Painel real

ESP32 gravado (só a aplicação, env `cabo`) a partir da box com `esptool --chip esp32 --no-stub` (o pacote do Debian não
traz o stub). Conectou pelo cabo e leu o preset 1. Firmware anterior (4 MB, com Wi-Fi e login salvos) em
`.local/panel-backup/panel-before.bin`; para voltar:

    esptool --chip esp32 --no-stub --port /dev/ttyUSB0 --baud 921600 write_flash 0 panel-before.bin

Na box: `waveboxctl start` / `waveboxctl stop` (religa os serviços).

## Presets do original (.prst)

    python tools/wavebox/preset-converter.py "GP-150 Firmware V1.1.1.bin" .local/presets Backup/*.prst   # venv do fx-studio
    ./wavebox-x32 --data data --store data/store --import presets/*.wp                      # na box, com ele parado

O número no nome do arquivo é o preset. IR de usuário (CAB) e captura no NS entram desligados. Em 2026-12-16 os 12
de `Backup/` foram gravados na box; o arquivo anterior está em `data/store.before-import`.

## Ligação com a pedaleira e configuração

Padrão (`tools/wavebox/wavebox.conf`): entrada 7 e saídas 5/6, o laço do bloco AMP "USB Loop" (firmware com USB Loop). O
bloco ligado põe a box no lugar da guitarra; desligado, só a pedaleira toca. Na box, o comando `waveboxctl`
(`status`, `stop`, `start`, `loop`, `direct`, `gain X`, `periods N`).

`direct` (entrada 2, saídas 1/2) soma a box depois da cadeia da pedaleira: medido em 2026-12-16, a cadeia fica muda
só com o bloco USB Loop ligado, e o som chega à mistura final ~12 dB abaixo do enviado.

## Cópia dos presets de uma pedaleira

    python3 tools/gp150/backup_presets.py DIR [--from 1 --to 12]     # no PC, com a GP-150 (firmware de fábrica) na USB

Um `.prst` por preset em `DIR` (que não pode existir), no formato que o `preset-converter.py` lê. Nada é gravado na pedaleira, mas ler
um preset o seleciona: edições não salvas nela se perdem. Só Linux.

## IRs de usuário no CAB

`--ir DIR`: cada `NN-nome.wav` (48 kHz) é um modelo do CAB, tocado pelo motor de IR da fábrica; `NN` (1..20) é o
"User IR NN" da pedaleira, que os `.prst` citam. O painel os pede como mais um bloco do protocolo de efeitos (só no
env `cabo`). Na box: `05-WALK2N.wav` (003) e `06-Justice_IR.wav` (007, escolha do usuário). Testado no PC com
`tools/wavebox/test.sh tools/wavebox/ir.test`; o som não foi comparado com o da pedaleira.

## XRUN na tela

O `wavebox-x32` manda `!xruns N` (texto entre os quadros) a cada 500 ms; o painel mostra sob o DSP.

## Não testado

- Cadeia mais cara com NAM (só este preset), 30 min seguidos, latência.
- A tela do painel com o NAM na lista (e o uso pelo toque).
- Instalar efeito VFX pelo painel e o reinício que se segue (`execv`).
- Serviço systemd; Bluetooth no kernel -compat.

## Modos de cadeia (série, paralelo, dual L/R)

Os do waveOD (`model/route.c`, `engine/chain_prog.c`), com as 12 posições da porta como as 2 linhas x 6 células, e
gravados no preset no formato do waveOD. Pelo cabo, o painel pede a mensagem `T_ROUTE` (0x3090, `struct
gp_route_view`) e a partir daí os índices do protocolo são blocos, não menus: é o que permite blocos repetidos. Pela
pedaleira (BLE, Suite) nada muda. Testes: `tools/wavebox/route.test`, `tools/wavebox/blocks.test`,
`fxprobe DIR route MENU:ID MENU:ID`; telas: `make -C wavebox/panel/sim BOX=1` e `wavebox/panel/sim/cadeia.txt`.
A opção "saída R = cópia de L" anula a segunda linha no dual.

## Gravar o painel pela box no kernel 6.18.55

Forma de atualizar o painel (ESP32, ligado na box pela USB, o CP2104 em `/dev/ttyUSB0`):

    wavebox/panel/tools/flash-panel.sh root@IP              # compila o env cabo, envia e grava a aplicação
    wavebox/panel/tools/flash-panel.sh root@IP --previous   # grava de volta a versão anterior
    BAUD=115200 wavebox/panel/tools/flash-panel.sh root@IP  # mais lento, se a 921600 falhar

O script grava só a aplicação (0x10000): bootloader e tabela de partições não mudam. Para a box, ele para o
`wavebox` (e o `usbsr-web`/`usbsr`, se estiverem rodando) e os religa ao sair, mesmo com erro. Tenta 3 vezes com
3 s de intervalo. A box já tem o esptool em `/root/wavebox/esptool-pio/esptool.py` (com o stub); o do Debian não serve.

Histórico: 3 escritas seguidas a 921600 passaram, 18 s cada (2026-12-16). Em 2026-12-22, a gravação da imagem
completa (bootloader, partições, boot_app0 e aplicação) parou em 7% com "device reports readiness to read but
returned no data"; a 460800 o chip parou de responder; com `chip_id` a 115200 ele respondeu (ESP32, MAC ok), mas
o envio do stub falhou com "Serial data stream stopped". Causa não confirmada (cabo, alimentação ou a placa USB
de áudio no mesmo hub). Até resolver, use o `flash-panel.sh` com a aplicação, que tem as tentativas.

## NAM Full

No bloco NAM, o parâmetro **Full** (ON/OFF, desligado por padrão, salvo no preset) troca o A2 Lite pelo modelo grande.
O Full não cabe em 32 bits, então roda no `waveod-nam` (64 bits, núcleo 2, `src/platform/linux/nam_helper.cpp`), que o
`wavebox-x32` inicia quando o encontra ao lado dele; sem ele o parâmetro não aparece. Os dois trocam o áudio por
`/dev/shm/waveod-nam`. Com Full o bloco atrasa 64 amostras (1,33 ms); o áudio espera até 600 us pelo resultado; se não vier, sai o Lite (a emenda estala
e não conta como xrun)
(`nam full: N blocks, M late` no `box.log`). Só um bloco por vez toca em Full. `tools/wavebox/build.sh` gera os dois;
copiar os dois para a box.

Os 9 dão a saída do módulo bit a bit no PC (qemu); só o UK 50JP foi medido na box.

Medido em 2026-12-16: `waveod-nam` sozinho no ritmo do áudio, 180 s por núcleo, média 917 us, pior 1047 us de 1333.
Dentro do `wavebox-x32`, cerca de 7 min em Full: 4 blocos atrasados, 0 xruns. Não testado: o som (comparação ou escuta),
a chave no painel real, dual com dois NAM, sessão longa.

**Uma reinicialização sem explicação:** a primeira execução do teste com Full derrubou a box, sem log (perdeu-se o que
não tinha ido para o disco). As duas seguintes, iguais ou mais longas, passaram.

## Depois que a box reinicia

Ela volta no kernel original, sem 32 bits, e o `waveod` falha com `Exec format error`. Do PC:
`tools/wavebox/kernel/try.sh root@IP compat` e, na box, `waveboxctl start`.


## Efeitos em C (nativos)

Um efeito portado (`src/blocks/gp150`, hoje os 9 AMPs **UK**: 45, 45+, 45JP, 50, 50+, 50JP, SLP, 800 e 900) roda no lugar do módulo de fábrica; `WAVEOD_NATIVE=0`
no ambiente volta ao módulo. `tools/wavebox/native/build.sh <code.bin>` confere o C contra o módulo bit a bit (qemu) e
`tools/wavebox/native/measure.sh root@IP` mede na box, no ritmo do áudio, depois de `tools/wavebox/fxprobe/build.sh`.

Os 9 dão a saída do módulo bit a bit no PC (qemu); só o UK 50JP foi medido na box.

Medido em 2026-12-16 (média por bloco de 64, limite 1333 us; o áudio de saída saiu idêntico nos dois):

| Cadeia | Módulo | C |
|---|---|---|
| UK 50JP | 103 us | 64 us |
| 2 x UK 50JP | 205 us | 131 us |
| Green OD, UK 50JP, CAB, G-Chorus, Pure, Hall | 339 us | 307 us |

## Versão nativa em 64 bits (AArch64)

`tools/wavebox/arm64/build-box.sh` gera `.local/arm64/wavebox` (aarch64): o mesmo app, painel, presets e rotas, com
os módulos da GP-150 traduzidos para AArch64 (`tools/wavebox/a64pack.py`, carregados por `src/platform/linux/a64_fx.c`) no lugar dos módulos da fábrica. Não usa `library.bin` nem
`cabs.bin`; dê a ele um `--store` próprio (os ids dos efeitos são outros). O binário é GPL-3.0-only.

    panelcli - -- ./wavebox --store data/vfx-arm64-store --card none < tools/wavebox/vfx-arm64.test     # na box

Os modelos NAM (`--nam DIR`) e os IRs do usuário (`--ir DIR`) entram nas listas de AMP e CAB. O CAB não é um módulo traduzido: é o
motor `engine/cabir` (1024 amostras, Volume, Low Cut e High Cut). O EQ paramétrico (18 parâmetros) fica com os últimos no valor padrão:
os presets guardam 15.

### Gabinetes de fábrica

    python3 tools/gp150/export_cabs.py "GP-150 Firmware V1.1.1.bin" SAIDA     # 35 WAVs e cabs.tsv; SAIDA não pode existir

Copie o conteúdo de `SAIDA` para `irs/factory/` na box (o `install-box.sh` não faz isso) e reinicie. Entram os 35 ou nenhum, antes dos
IRs do usuário, na ordem em que os presets os citam. Saem do firmware de fábrica: uso local, sem redistribuir.

Na box, o `waveboxctl` sobe o `wavebox` (64 bits) com os presets em `data/vfx-arm64-store`. O `wavebox-x32` (32 bits, presets em `data/store`)
não tem mais escolha no `wavebox.conf`: roda-se à mão, por `run-box.sh`.

O painel precisa do firmware desta branch (`wavebox/panel/tools/flash-panel.sh root@IP`): a box avisa que o catálogo é todo dela
(bit 1 da resposta de cada lista) e o painel esconde a lista embutida da GP-150 e a loja VFX. Com o `wavebox-x32` o
painel continua como antes.
