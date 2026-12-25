# Guia: o que dá para fazer com a GP-150 e a wavebox

Situação em 2026-12-17. Detalhes técnicos e medições: [linux.md](linux.md).

## As três formas de tocar

| Forma | Quem processa o som | O que precisa | Situação |
|---|---|---|---|
| **1. Só a GP-150** | a pedaleira | a GP-150 | o uso normal; a wavebox não entra |
| **2. GP-150 + wavebox** | a box (a pedaleira é a placa de som) | GP-150 no USB da box, painel no USB da box | **funciona, é o que está instalado** |
| **3. Só wavebox, sem GP-150** | a box | uma interface de áudio USB no lugar da pedaleira | **não testado** |

Sobre a forma 3: o programa aceita outra placa (`--card NOME`), mas ela precisa dar 48 kHz, 32 bits e blocos de 64
amostras. A placa interna da box (`aq222`) não serve como está: entrada e saída ficam em dispositivos separados, e o
programa abre um só.

## Na forma 2: dois programas na box

O `waveboxctl` sobe o `wavebox`. O `wavebox-x32` é à parte (`run-box.sh`, sem escolha no `wavebox.conf`). Cada um tem os seus presets.

| | `wavebox-x32` | `wavebox` (ativo agora) |
|---|---|---|
| Programa | `wavebox-x32` (32 bits) | `wavebox` (64 bits) |
| Efeitos | os da GP-150, tirados do firmware da Valeton | os mesmos módulos da GP-150, traduzidos para AArch64 (`.va64`) |
| Amps NAM (`.nam`) | A2 Lite e A2 Full | A2 Lite e A2 Full |
| IRs de usuário no CAB | sim | sim (`irs/NN-nome.wav`, 48 kHz, até 2048 amostras; convolução própria, uns 8% de DSP cada) |
| Presets | `data/store` | `data/vfx-arm64-store` |
| Arquivos da Valeton | necessários (`data/`) | não precisa |
| Kernel da box | o "compat" (aceita 32 bits) | 64 bits basta (não testado no kernel original) |
| Importar `.prst` do original | sim | não testado |

## Modo só NAM: `usbsr` (amp duplo, A2 Full)

O primeiro modo feito para o USB Loop, num programa à parte (projeto `linux-gp150/usb-send-return`): só NAM + IR, um ou
dois amps, lite ou full, cada um com pan, nível e IR. Os dois amps rodam em paralelo, um em cada núcleo. Não tem os
outros efeitos. Não roda junto com o `waveod`.

    waveboxctl stop
    systemctl start usbsr-web usbsr     # página em http://IP-da-box:8081/
    systemctl stop usbsr usbsr-web      # antes de voltar ao waveboxctl start

Na pedaleira, o bloco AMP tem de estar em "USB Loop". A tela BOX do painel com o firmware atual não foi testada com o
`usbsr`; use a página web.

## Comandos (na box, por SSH)

    waveboxctl status            # o que está rodando, xruns, níveis
    waveboxctl start | stop      # stop religa o usbsr / gpchain que estavam ativos
    waveboxctl auto              # qualquer placa de som USB que for ligada vira a placa do waveod (padrão, AUTO=1)
    waveboxctl card NOME [IN [L,R]]   # uma placa fixa; NOME vem de cat /proc/asound/cards (o padrão é entrada 1, saídas 1,2)
    waveboxctl loop              # a GP-150 no bloco AMP "USB Loop" da pedaleira (entrada 7, saídas 5/6)
    waveboxctl direct            # a GP-150 com a guitarra seca, somada depois da cadeia da pedaleira (entrada 2, saídas 1/2)
    waveboxctl av also|only|off  # saída AV da box: também (padrão) | só nela | desligada
    waveboxctl gain 0.3          # volume de saída, de 0 a 3
    waveboxctl avgain 2          # volume só da AV (o hardware dela já está no máximo): 2 = +6 dB, picos arredondados
    waveboxctl periods 3         # 2 a 8: menos = menos latência, mais risco de corte
    waveboxctl usbreset          # placa USB começou a soar mal: reinicia o controlador USB (uns 20 s sem som)
    waveboxctl log

**Som ruim numa placa de velocidade plena** (Pocket Master, Momix-Cab): o controlador USB da box (Amlogic S4) pode
entrar num estado em que repete dados antigos, na entrada (uma amostra errada por pacote de 1 ms) e na saída (soa como
um drive). Reiniciar o `wavebox` não limpa; `waveboxctl usbreset` ou reiniciar a box, sim (medido em 2026-12-22 na
entrada: 874 para 10 amostras erradas por segundo). O que provoca o estado não se sabe. A GP-150 (alta velocidade) e a
saída AV não mostraram o defeito.

No modo `loop`, ligar o bloco USB Loop na pedaleira põe a box no lugar da guitarra; desligado, toca só a pedaleira.
O modo exige o firmware da pedaleira com o modelo "USB Loop".

**O `wavebox` sobe sozinho no boot** (`wavebox.service`, instalado por `tools/wavebox/install-box.sh root@IP`, que também faz a instalação de uma box nova). Sem a GP-150 ou o painel ele espera e abre quando aparecem. Para reiniciar na box, com o `wavebox.conf` e o binário novos: `systemctl restart wavebox` (ou `systemctl reload wavebox`); para parar só o programa: `systemctl stop wavebox`. Para o `wavebox-x32`, antes é preciso
voltar ao kernel compat (no PC: `tools/wavebox/kernel/try.sh root@IP compat`).

## Escolher a placa: qualquer uma, automático

São duas escolhas: o programa (`wavebox` ou `wavebox-x32`) e a **placa** (por onde entra a guitarra e
sai o som).

Com `AUTO=1` (padrão do `wavebox.conf`), ao ligar **qualquer placa de som USB** a regra `92-wavebox-plug.rules` chama
`waveboxctl plug NOME`, logo, espera o mixer da placa assentar (até 12 s) e o `waveod` reinicia com a placa nova. A troca sem reinício (SIGHUP) existe no programa, mas deu xruns na Momix-Cab, então não é usada. A GP-150 usa os canais dela (`loop`: entrada 7, saídas 5/6);
qualquer outra usa a entrada 1 e as saídas 1,2. Se a placa já é a da configuração, nada reinicia, e a saída AV interna
(`aq222`) nunca é escolhida. A placa tem de dar 48 kHz e blocos de 64 amostras (veja a forma 3 acima); senão o log diz o que
faltou. Para fixar uma placa: `waveboxctl card NOME`, ou `waveboxctl loop` / `waveboxctl direct` para a GP-150.

**Saída AV da box (`AV=` no `wavebox.conf`, `waveboxctl av ...`):** `also` (padrão) toca o mesmo som na placa e na AV, que tem
relógio próprio: a fila é reamostrada e, se a AV falhar, o som da placa continua. `only` toca só na AV; `off` só na placa.

Na tela de **Ajustes > Áudio** do painel, a linha **PLACA** tem AUTO, GP-150, MOMIX AV e MOMIX USB (o firmware do painel
ainda não lista outras placas). AUTO liga o `AUTO`; os outros o desligam e fixam a placa (`loop`, `momix`: Momix-Cab com
`AV=only`, `momix usb`: Momix-Cab com `AV=off`). Escolher reinicia o `waveod` por uns 3 s. Instalado por
`tools/wavebox/install-box.sh`. Testado com a GP-150; o caminho de uma placa genérica não foi testado com outra placa de verdade.

## Momix-Cab (JOYO) no lugar da GP-150

`waveboxctl momix` põe a guitarra na Momix-Cab (USB, mono, S16) e o som só na saída AV da box (`aq222`: `AV=only`), com a fila de
saída reamostrada (os dois relógios são independentes). Não use a saída da própria Momix (`waveboxctl momix usb`, `AV=off`, ou
`AV=also`): ela devolve a guitarra limpa e dá eco. `waveboxctl loop` e `waveboxctl direct` voltam para a GP-150. Em `AUTO` a
Momix-Cab é uma placa como outra qualquer (saída na placa e na AV, `AV=also`): para o som só na AV, `waveboxctl momix`.

- O `waveod` não sai se a placa some: roda em silêncio e abre de novo quando ela volta (a Momix, a cada segundo). O
  painel continua ligado, e a porta serial dele também é reaberta se trocar de número (`ttyUSB0` para `ttyUSB1`).
- Os volumes (`AVVOL`, `MICVOL`, `PCMVOL`) e o ganho de entrada (`INGAIN`) ficam no `wavebox.conf`.
- **Ruído de "metralhadora" no fone da AV:** o plugue AV leva também vídeo composto. Sem o HDMI, a saída composta liga
  e o vídeo vaza no áudio. O `stv3000-audio.sh` a desliga (`/sys/class/drm/card*-Composite-1/status`).
- O sistema de arquivos da box grava a cada 180 s: depois de uma queda de energia, o que foi alterado há pouco pode voltar
  ao que era. O `save` da tela de ajustes usa `fsync`.

## NAM

1. Copie o arquivo `.nam` para `/root/wavebox/nam/` (até 32 arquivos; o nome aparece com até 16 letras).
2. `waveboxctl restart`.
3. No painel: bloco AMP, tipo **NAM**, escolha o modelo.

Parâmetros: Gain, Volume e **Full**. Desligado usa o A2 Lite; ligado usa o A2 Full.

- **`wavebox`:** o NAM roda dentro do próprio programa. Um **Full** roda num núcleo só dele e responde um bloco
  depois: **+1,33 ms** (dois Full em série, +2,67 ms). São até dois ao mesmo tempo e, no paralelo e no dual, **um por
  fileira**: um Full a mais toca como Lite. No paralelo e no dual, a fileira com menos Full é atrasada o mesmo tanto (menos quando uma das
  fileiras está vazia). O limite de DSP passa a contar por fileira: o que é comum mais a fileira mais pesada.
- **`wavebox-x32`:** só um bloco por vez toca em Full, num processo separado, com 1,33 ms a mais de atraso.

Medido com a placa de som (`wavebox`, bloco de 1333 us, `periods 3`, sem tocar): dual com os 12 blocos ligados
(um Full e um Lite em cada fileira, dois cabs, gate, drive, EQ, chorus, delay e reverb), pior bloco de 1007 us e
nenhum xrun em cerca de 90 s. O número de DSP na tela não muda com o Full: conta 22% por NAM, ligado ou não.

## Teste de estabilidade, desempenho e xruns

No PC, com o `wavebox` tocando: `tools/wavebox/soak.sh root@IP [SEGUNDOS] [load]` (`soak.py` roda na box, só com o `python3`
dela, e não mexe no programa). Sem `load` só observa (60 s se não disser outro tempo). Com `load` ocupa também a CPU, a memória e o disco, em
partes de 25 s ou mais. A cada 10 s mostra o pior bloco (o limite é 1333 us), os xruns da placa e da AV, os blocos atrasados, a
temperatura, o uso da thread de áudio e o dos outros núcleos. Reprova se houver xrun, queda da placa ou reinício do `wavebox`.
As saídas ficam em `.local/soak`.

O uso do núcleo do áudio visto no `top` não serve: o kernel o amostra a cada 4 ms, que são exatos 3 blocos, sempre no mesmo
ponto do bloco. O teste usa o tempo exato da thread (`schedstat`).

## Wi-Fi da box

O chip (W1, SDIO `8888:8888`) não tem driver no kernel da box. `tools/wavebox/kernel/modules-mainline.sh` compila `aml_sdio` e
`vlsicomm` para o `6.18.55-meson64`, e `tools/wavebox/wifi/install-wifi.sh root@IP` os instala com o `wavebox-wifi.service`, que
os carrega no boot, antes do áudio, e inicia o `wpa_supplicant@wlan0`. A rede é escolhida no painel (Ajustes > Rede > CONECTAR A
BOX) e fica em `/etc/wpa_supplicant/wpa_supplicant-wlan0.conf`. O cabo tem prioridade quando os dois estão ligados.

O driver inventa um MAC a cada boot: `/etc/systemd/network/10-wavebox-wlan0.link` o fixa, para o IP não mudar.

Se o driver travar a box no boot, desligar e ligar: o boot seguinte o deixa de fora (marca em `/var/lib/wavebox-wifi.loading`).
Para tentar de novo: `wavebox-wifi retry`. Para desligar de vez: `systemctl disable wavebox-wifi`. Com outro kernel, compilar de novo.

Medido em 22/12/2026 com o `soak.sh`: 35 Mbit/s em cada sentido sem xruns; carregar o driver com o áudio tocando custou 1 xrun.

## Painel (ESP32)

**Ajustes** (firmware do cabo): a engrenagem, entre o salvar e o Wi-Fi na barra de cima, abre a tela com o voltar e quatro abas na mesma linha: **Áudio**
(placa, canais, saída AV e pela placa, ganho de entrada e de saída, volume da saída AV, mic e saída da Momix), **Rede** (Wi-Fi e cabo), **Disco** (`/`, RAM,
modelos NAM) e **Sobre** (versões, kernel, temperatura). Os valores valem na hora e são gravados no `wavebox.conf` ao
soltar o controle. O painel pede ao `waveod` por linhas `#cfg get | set CHAVE VALOR | save` e ele responde com `!cfg|...`
(`src/platform/linux/settings.c`, `wavebox/panel/src/ui_settings.cpp`). Sem resposta da box, o aviso aparece
no pé da tela. No simulador: `sim/build/sim PASTA < sim/ajustes.txt` (ou `sim/wifi.txt`, os estados do Wi-Fi). A tela está girada 180 graus.

**Wi-Fi do painel:** começa desligado. Liga ao abrir a tela de efeitos (adicionar efeito), se houver rede guardada, ou ao conectar
pela tela do Wi-Fi, e continua ligado até o painel reiniciar (só procurar redes não o deixa ligado). O site é acessado apenas pela tela de efeitos. O log da box mostra cada conexão
(`panel: Wi-Fi: ...`).

O firmware gravado agora fala com a box pelo cabo USB. No motor `vfx-arm64` ele mostra só o que a box tem; no `gp150` mostra a
lista da GP-150 como antes.

- Voltar ao firmware anterior do painel (no PC, na pasta `wavebox/panel/`): `tools/flash-panel.sh root@IP --previous`.
- Usar o painel direto na pedaleira, por Bluetooth, sem a box: gravar a outra variante, `pio run -e wt32-sc01 -t upload`,
  com o painel no USB do PC.

## Se der errado

| Sintoma | O que fazer |
|---|---|
| Sem som | `waveboxctl status`; no modo `loop`, o bloco USB Loop está ligado? |
| Muito chiado com alto ganho | ligue o noise gate |
| Painel não lista os efeitos | `waveboxctl restart` |
| `wavebox` com problema | rodar o `wavebox-x32` por `run-box.sh` |
| `Exec format error` | a box voltou ao kernel original: veja o kernel compat acima, ou use o `wavebox` (64 bits) |
