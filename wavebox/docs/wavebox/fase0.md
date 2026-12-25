# waveOD GP-150 na wavebox: fase 0 (2026-12-16)

Box S905W2 (4x A35), kernel de teste 6.18.55-meson64-compat (CONFIG_COMPAT + KVM). Bloco de 64 quadros = 1333 us.

## Medido
- Efeitos no próprio `fx.c`, processo armhf: 682 casos (4 ajustes por modelo, 1 por gabinete extra), na janela de fábrica
  e movidos: **todos idênticos bit a bit** ao Unicorn. NS ClONE fora (o waveOD não o carrega).
- Cadeias no CPU 3, SCHED_FIFO, um bloco a cada 1333 us, 20 s, sem E/S de áudio:

| Cadeia | média | p99,9 | pior |
|---|---|---|---|
| 8 efeitos (a do `gpchain`, 474 us lá) | 465 | 512 | 564 |
| 12 blocos, os modelos mais caros | 603 | 702 | 711 |

- NAM (`MasterOF.nam`), CPU 3, sem FIFO, 20 s:

| Submodelo | armhf média / pior | aarch64 média / pior |
|---|---|---|
| lite | 269 / 379 | 234 / 6159 |
| full | 1759 / 4392 (não cabe) | 836 / 2102 |

  armhf e aarch64 dão o mesmo som (ESR 6e-14 e 2e-12). Os piores casos sem FIFO incluem preempção.

## Não medido
Cadeia e NAM juntos; ALSA e xruns; execução longa; latência; Bluetooth no kernel novo.

## Recomendação
NAM **lite no mesmo processo armhf**: 564 + 379 us de pior caso somado cabe num núcleo (estimativa, não medido junto).
NAM full exige outro núcleo (+1,33 ms de latência em pipeline) e, além disso, portar o kernel NEON 8x8 para ARMv7 ou um
processo aarch64 separado.

## Achado no carregador
`fx.c` não zerava o estado que o módulo guarda depois do código: o `AMP Z38 CL` saía diferente conforme o modelo anterior
no bloco. Corrigido aqui em `load()`; o waveOD da pedaleira tem o mesmo código (não testado nela).

## Kernel de teste
`tools/wavebox/kernel/`: `prepare.sh`, `build.sh`, `modules.sh`, `install.sh`, `try.sh probe|compat` (um boot só: o U-Boot
regrava o `boot.config` antigo antes de arrancar o kernel). Sem os patches de vídeo do S4: sem imagem na HDMI.
Medição: `tools/wavebox/bench.sh`. Um serviço (provavelmente o de Bluetooth) ainda tenta carregar módulos do kernel antigo.
