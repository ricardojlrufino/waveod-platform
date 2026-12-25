# waveOD GP-150 na wavebox: arquitetura

A wavebox (Amlogic S905W2, 4 x Cortex-A35, Debian) roda o processamento de efeitos; a GP-150 entra com a guitarra e a
saída, pela USB; um WT32-SC01 (ESP32) é a tela.

```
guitarra -> GP-150 ==USB audio==> wavebox: wavebox-x32 ==USB audio==> GP-150 -> saída
            (bloco USB Loop)        ^
                                    | serial USB, 921600
                                    v
                          WT32-SC01: tela de toque
```

Detalhes de uso, testes e pendências: [linux.md](linux.md). Medições da fase 0: [fase0.md](fase0.md).

## Como os efeitos rodam

- **São os módulos de fábrica da GP-150.** Código Cortex-M7 (Thumb) já compilado, que o A35 executa em modo 32 bits.
  Nada é emulado nem reescrito: o `wavebox-x32` é um processo **armhf** num kernel arm64 com `CONFIG_COMPAT`.
- **Nos mesmos endereços da pedaleira.** O processo mapeia as regiões de código, OCRAM e SDRAM dela
  (`memory.c`); o `fx.c` do firmware carrega cada módulo ali. Um segundo uso do mesmo efeito é relocado (`reloc.c`).
- **Cadeia de 12 blocos em série**, em blocos de 64 quadros a 48 kHz. A cada bloco, `fx_process` chama o `Process`
  de cada efeito na ordem da cadeia.
- **NAM** é um modelo do bloco AMP, em C++ (NeuralAmpModelerCore, NEON), no mesmo processo (`nam_block.c`). O A2 Lite roda ali;
  o Full, opcional, roda num processo de 64 bits (`linux.md`, "NAM Full").
- **IRs** `.wav` são modelos do bloco CAB, tocados pelo próprio motor de IR da fábrica (`ir.c`).
- **Presets** no formato do waveOD, num arquivo que imita a flash da pedaleira (`flash.c`).

Os módulos e a biblioteca saem do firmware de fábrica: uso local, sem redistribuir.

## Como fica em tempo real

O prazo é de **1333 us por bloco** (64 quadros). Atrasou, há um corte (xrun).

| Medida | Para quê |
|---|---|
| Thread de áudio `SCHED_FIFO` 80, presa na CPU 3 | nada de prioridade normal a interrompe |
| Processo movido para o cgroup raiz | o kernel da box (`RT_GROUP_SCHED`) só dá tempo real ali |
| Thread principal (painel, presets) na mesma CPU, sem tempo real | só roda no intervalo entre blocos, como o laço principal do pedal sob a interrupção de áudio |
| `audio_sync()` antes de tirar um efeito ou NAM | nunca se libera o que o áudio está usando |
| `mlockall` e `PR_SET_THP_DISABLE` | sem falta de página; huge pages causavam uma parada de 5 ms |
| Memória dos efeitos reservada na partida | trocar de efeito não pede memória ao sistema (o NAM pede, na thread principal) |
| Flush-to-zero e default NaN, como o original | ligados pelo `fx_setup` antes de criar a thread de áudio, que os herda |
| ALSA direto (`hw:`), captura e saída ligadas, fila de 3 x 64 quadros (4 ms) | latência baixa; um xrun reinicia os dois fluxos |
| Silenciar com rampa ao trocar preset ou efeito | sem estalo |

Medido na box:

- Preset com NAM Lite: bloco de ~0,5 ms, pior 574 us, 0 xruns nas execuções de teste.
- Cadeia de 12 efeitos sem NAM (fase 0): mediana 609 us, pior 711 us. NAM Lite sozinho: pior 379 us.

Não medido: a latência total (guitarra até a saída), 30 minutos seguidos como aceite, e a cadeia mais cara com NAM.

## Como funciona o painel

- **A box é a dona do estado.** O painel só mostra e pede mudanças; presets, efeitos e som ficam na box.
- **Mesmo protocolo do Bluetooth.** O ESP32 fala o protocolo do editor (o do Valeton Suite) como falava com a
  pedaleira: `pedal.c` e as telas são os mesmos, e na box `bt_suite.c` e `suite.c` são os do firmware. Mudou o
  transporte (`uart.cpp` no painel, `link.c` na box).
- **Na serial:** cada pacote vai num quadro COBS entre zeros (`cobs.h`). O texto entre os quadros é log. Um "estou
  aqui" a cada 500 ms; 2 s sem nada é desconexão, e ele reconecta sozinho.
- **Nos dois sentidos:** o que se toca na tela vira um pedido; o que muda na box (preset, parâmetro, bloco) é
  enviado ao painel.
- **NAM e IRs** aparecem como efeitos instalados, nas listas de AMP e CAB: a box os anuncia na conexão, sem
  regravar o painel quando se acrescenta um arquivo.
- **XRUN:** a box manda o contador de cortes como uma linha de texto, mostrada sob o DSP.

Firmware do painel: `wavebox/panel/`, ambiente `cabo` (`pio run -e cabo`); o ambiente antigo continua sendo o do Bluetooth.

## Operação

Na box, o comando `waveboxctl` inicia, para e configura (canais, ganho, períodos): `waveboxctl help`. Ainda não sobe no
boot, e o kernel com `CONFIG_COMPAT` vale por um boot só.
