# Guia: o que dá para fazer com a GP-150 e a TV box

Situação em 2026-12-17. Detalhes técnicos e medições: [linux.md](linux.md).

## As três formas de tocar

| Forma | Quem processa o som | O que precisa | Situação |
|---|---|---|---|
| **1. Só a GP-150** | a pedaleira | a GP-150 | o uso normal; a TV box não entra |
| **2. GP-150 + TV box** | a box (a pedaleira é a placa de som) | GP-150 no USB da box, painel no USB da box | **funciona, é o que está instalado** |
| **3. Só TV box, sem GP-150** | a box | uma interface de áudio USB no lugar da pedaleira | **não testado** |

Sobre a forma 3: o programa aceita outra placa (`--card NOME`), mas ela precisa dar 48 kHz, 32 bits e blocos de 64
amostras. A placa interna da box (`aq222`) não serve como está: entrada e saída ficam em dispositivos separados, e o
programa abre um só.

## Na forma 2: dois motores na box

Só um roda por vez. Cada um tem os seus presets, e trocar não apaga nada.

| | `waveod gp150` | `waveod og` (ativo agora) |
|---|---|---|
| Programa | `waveod-box` (32 bits) | `waveod-og` (64 bits) |
| Efeitos | os da GP-150, tirados do firmware da Valeton | 55 do OpenGP150 (recriações, não soam idênticos) |
| Amps NAM (`.nam`) | A2 Lite e A2 Full | A2 Lite e A2 Full |
| IRs de usuário no CAB | sim | não |
| Presets | `data/store` | `data/og-store` |
| Arquivos da Valeton | necessários (`data/`) | não precisa |
| Kernel da box | o "compat" (aceita 32 bits) | 64 bits basta (não testado no kernel original) |
| Importar `.prst` do original | sim | não testado |

## Modo só NAM: `usbsr` (amp duplo, A2 Full)

O primeiro modo feito para o USB Loop, num programa à parte (projeto `linux-gp150/usb-send-return`): só NAM + IR, um ou
dois amps, lite ou full, cada um com pan, nível e IR. Os dois amps rodam em paralelo, um em cada núcleo. Não tem os
outros efeitos. Não roda junto com o `waveod`.

    waveod stop
    systemctl start usbsr-web usbsr     # página em http://IP-da-box:8081/
    systemctl stop usbsr usbsr-web      # antes de voltar ao waveod start

Na pedaleira, o bloco AMP tem de estar em "USB Loop". A tela BOX do painel com o firmware atual não foi testada com o
`usbsr`; use a página web.

## Comandos (na box, por SSH)

    waveod status            # o que está rodando, xruns, níveis
    waveod start | stop      # stop religa o usbsr / gpchain que estavam ativos
    waveod og | gp150        # troca de motor
    waveod loop              # a box no bloco AMP "USB Loop" da pedaleira (entrada 7, saídas 5/6)
    waveod direct            # guitarra seca na box, somada depois da cadeia da pedaleira (entrada 2, saídas 1/2)
    waveod momix             # guitarra na Momix-Cab, som na saída AV da box (waveod momix usb: sai pela Momix)
    waveod gain 0.3          # volume de saída, de 0 a 3
    waveod periods 3         # 2 a 8: menos = menos latência, mais risco de corte
    waveod log

No modo `loop`, ligar o bloco USB Loop na pedaleira põe a box no lugar da guitarra; desligado, toca só a pedaleira.
O modo exige o firmware da pedaleira com o modelo "USB Loop".

**Depois de reiniciar a box o `waveod` não sobe sozinho.** Rode `waveod start`. Para o motor `gp150`, antes é preciso
voltar ao kernel compat (no PC: `tools/tvbox/kernel/try.sh root@IP compat`).

## Momix-Cab (JOYO) no lugar da GP-150

`waveod momix` põe a guitarra na Momix-Cab (USB, mono, S16) e o som na saída AV da box (`aq222`), com a fila de saída
reamostrada (os dois relógios são independentes). Não use a saída da própria Momix (`waveod momix usb`): ela devolve a
guitarra limpa e dá eco. `waveod loop` e `waveod direct` voltam para a GP-150.

- O `waveod` não sai se a placa some: roda em silêncio e abre de novo quando ela volta (a Momix, a cada segundo). O
  painel continua ligado, e a porta serial dele também é reaberta se trocar de número (`ttyUSB0` para `ttyUSB1`).
- Os volumes (`AVVOL`, `MICVOL`, `PCMVOL`) e o ganho de entrada (`INGAIN`) ficam no `waveod.conf`.
- **Ruído de "metralhadora" no fone da AV:** o plugue AV leva também vídeo composto. Sem o HDMI, a saída composta liga
  e o vídeo vaza no áudio. O `stv3000-audio.sh` a desliga (`/sys/class/drm/card*-Composite-1/status`).
- O sistema de arquivos da box grava a cada 180 s: depois de uma queda de energia, o que foi alterado há pouco pode voltar
  ao que era. O `save` da tela de ajustes usa `fsync`.

## NAM

1. Copie o arquivo `.nam` para `/root/waveod-tvbox/nam/` (até 32 arquivos; o nome aparece com até 16 letras).
2. `waveod restart`.
3. No painel: bloco AMP, tipo **NAM**, escolha o modelo.

Parâmetros: Gain, Volume e **Full**. Desligado usa o A2 Lite; ligado usa o A2 Full.

- **`waveod og`:** o NAM roda dentro do próprio programa. Um **Full** roda num núcleo só dele e responde um bloco
  depois: **+1,33 ms** (dois Full em série, +2,67 ms). São até dois ao mesmo tempo e, no paralelo e no dual, **um por
  fileira**: um Full a mais toca como Lite. No paralelo e no dual, a fileira com menos Full é atrasada o mesmo tanto (menos quando uma das
  fileiras está vazia). O limite de DSP passa a contar por fileira: o que é comum mais a fileira mais pesada.
- **`waveod gp150`:** só um bloco por vez toca em Full, num processo separado, com 1,33 ms a mais de atraso.

Medido com a placa de som (`waveod og`, bloco de 1333 us, `periods 3`, sem tocar): dual com os 12 blocos ligados
(um Full e um Lite em cada fileira, dois cabs, gate, drive, EQ, chorus, delay e reverb), pior bloco de 1007 us e
nenhum xrun em cerca de 90 s. O número de DSP na tela não muda com o Full: conta 22% por NAM, ligado ou não.

## Painel (ESP32)

**Ajustes** (firmware do cabo): a engrenagem, no canto superior direito (verde = box conectada), abre a tela com quatro abas: **Áudio**
(ganho de entrada e de saída, volume da saída AV, mic e saída da Momix), **Rede** (Wi-Fi e cabo), **Disco** (`/`, RAM,
modelos NAM) e **Sobre** (versões, kernel, temperatura). Os valores valem na hora e são gravados no `waveod.conf` ao
soltar o controle. O painel pede ao `waveod` por linhas `#cfg get | set CHAVE VALOR | save` e ele responde com `!cfg|...`
(`src/platform/linux/settings.c`, `panel/src/ui_settings.cpp`). A tela está girada 180 graus.

O firmware gravado agora fala com a box pelo cabo USB. No motor `og` ele mostra só o que a box tem; no `gp150` mostra a
lista da GP-150 como antes.

- Voltar ao firmware anterior do painel (no PC, na pasta `panel/`): `tools/flash-box.sh root@IP --previous`.
- Usar o painel direto na pedaleira, por Bluetooth, sem a box: gravar a outra variante, `pio run -e wt32-sc01 -t upload`,
  com o painel no USB do PC.

## Se der errado

| Sintoma | O que fazer |
|---|---|
| Sem som | `waveod status`; no modo `loop`, o bloco USB Loop está ligado? |
| Muito chiado com alto ganho | ligue o noise gate |
| Painel não lista os efeitos | `waveod restart` |
| Motor novo com problema | `waveod gp150` |
| `Exec format error` | a box voltou ao kernel original: veja o kernel compat acima, ou use `waveod og` |
