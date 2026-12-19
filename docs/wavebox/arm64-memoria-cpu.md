# vfx-arm64 na box: memória, CPU e troca de presets (medido em 2026-12-18)

Box: Aquário STV-3000 (S905W, 4× A35, 1,9 GB), kernel `6.18.55-meson64-compat` (**com** CONFIG_COMPAT), overcommit 0,
CommitLimit 984 MB, max_map_count 65530. Os números abaixo são do `waveod-arm64` / do loader `a64load.c`, em processo de 64 bits.

## O que NÃO foi medido

- **Os erros que o usuário viu.** Não estão registrados e não foram reproduzidos; as mensagens ainda são necessárias.
- **Kernel sem CONFIG_COMPAT.** A box ficou no kernel `-compat` o tempo todo (não foi trocado). Um processo de 64 bits roda igual nos dois,
  mas nenhum teste foi feito no kernel puro 64 bits.
- Sessão longa de **cadeia cheia com áudio real**: só 4 min com o preset que estava carregado (0 xruns, pior bloco 838 µs) e a cadeia
  sintética abaixo (60 s). Não houve sessão de horas.
- `lsrs/asrs` com C lido depois (recusados pelo tradutor) e o limite de slots da store (não vale para `.va64`): não tocados.
- Bit a bit: `a64check.py -j 5` **não** foi rodado de novo, porque a arena não foi encolhida.

## Ferramenta

`a64mem` (harness em C, sem placa de som, linkado com o `a64load.c` real): para cada um dos 160 `.va64`, carrega, `init`, 4000 blocos de 64
quadros (2000 com os knobs no padrão, 2000 no máximo), lê o `/proc/self/smaps` da arena e libera. Modo `-c N`: uma cadeia de 9 blocos em
tempo real (um bloco de 1333 µs por vez) durante N segundos. `-l` liga `mlockall(MCL_CURRENT|MCL_FUTURE|MCL_ONFAULT)` como o motor.
Fonte: o harness ficou no scratchpad da sessão, não está no repositório.

## Memória: não é a causa do OOM de antes

- Arena de cada módulo: `memsz` = 2080 MB mapeados com `MAP_NORESERVE` (não conta no CommitLimit com overcommit 0).
- Com `MCL_ONFAULT`, residente por efeito: **6 a 12 MB** (1 de 160 com 6 MB, 12 com 8 MB, 34 com 10 MB, 4 com 12 MB).
- Cadeia de 9 blocos (os mais caros de cada categoria): **81,9 MB** de arena, **85,8 MB** de VmRSS, constante durante 60 s.
- Troca de 200 presets com o `panelcli` (motor `waveod-arm64`): VmRSS estável em ~15 MB, 20 a 22 mapeamentos, nenhum OOM no `dmesg`.
- O OOM anterior (1,83 GB residentes) vinha do `MCL_FUTURE` sem `ONFAULT`, que travava a arena inteira. Não reintroduzir.
- `VmLck` no `/proc/PID/status` mostra ~17–19 GB com `ONFAULT`: é o tamanho virtual marcado, não memória residente. Não se assusta com ele.
- Suspeita 1 (carregamento sob demanda): confirmada no código. `load()` em `a64_fx.c` carrega um módulo por bloco e `unload()` libera com
  `munmap` antes de carregar o seguinte.

## Causa raiz encontrada e corrigida: `a64_load` levava 276 ms por módulo

`a64load.c` chamava `__builtin___clear_cache(base, base + memsz)` sobre a arena toda. Só a imagem (`isize`, ~2,8 MB em soma nos 160)
tem código; o resto são zeros. Corrigido para `base + isize`.

| | antes | depois |
|---|---|---|
| `a64_load` por módulo | 276,4 a 278,9 ms (160 de 160) | 0,24 a 0,35 ms |
| carregar uma cadeia de 9 blocos | 2496 ms | 8,3 ms |
| page-faults no carregamento + 4000 blocos | ~1044 | ~5 |

Efeito visível: antes, cada troca de efeito ou de preset segurava a thread que chama `load()` por 0,28 s por bloco (2,5 s no preset de 9
blocos); isso é candidato a ser um dos "erros" da troca de presets, mas **não foi confirmado** com o relato do usuário.

## CPU por efeito (tempo de `a64_process` de 64 quadros, 1333 µs de orçamento)

Tabela completa dos 160: `a64mem -l vfx-a64` na box (saída em `/root/a64mem-lock.txt`). Resumo:

- `cost` do `.va64` bate com o medido (cost 22 → 306 µs; 1 µs de medição ≈ 0,075%).
- Mais caros (média): AMP/WAH Penesas 306 µs, NR UK 50JP 286, UK 50+ 262, RVB Tube Spring 264, MOD Freeze 98 (média) mas **pior bloco 419 µs**.
- Baratos: PRE Gate 6 a 8 µs, EQ ~21 µs, DLY Pure 15 µs.
- Nenhum efeito sozinho passa de 1333 µs. Nenhuma saída não finita (`bad` = 0 nos 160).

## Cadeia cheia (9 blocos, todos no módulo mais caro da categoria, cost total 129)

Esta cadeia é o pior caso por construção, não um preset real:
média **1458 a 1465 µs**, pior 2387 µs, **70% dos blocos acima de 1333 µs**. Passar de 100% de custo dá estouro por definição; o
loader não limita isso, a UI do GP-150 é que mostra o custo. Presets reais testados (`cost` 6 a 54 no `panelcli`) ficam bem abaixo.

## Troca de presets (`panelcli`, `waveod-arm64 --card none`, 8 presets × 25 ciclos)

Com o motor 32 bits da box **parado**: 202 trocas, saída 0, 0 xruns, pior bloco 1620 µs, 26 blocos tardios, todos de CPU
(1,5 a 1,6 ms de CPU, 0 page-faults). Não identifiquei qual preset/troca os provoca; o `cost` dos presets vai até 54.

Com o motor 32 bits **rodando ao mesmo tempo**: blocos tardios de 5 a 34 ms com ~900 µs de CPU, 0 faults, 1 a 2 trocas de contexto
(a thread ficou sem núcleo). Isso é contenção entre dois processos com a mesma afinidade fixa (`main.c:67` e `SCHED_FIFO`), não
um defeito do motor de 64 bits; teste de preset só vale com o outro motor parado.

## Sessão de áudio real

`waveod vfx-arm64` por 4 min (preset que estava na store): 0 xruns, pior bloco 838 a 873 µs de 1333. Depois voltei para `vfx-gp150`.

## Pendências

1. As mensagens de erro do usuário no motor vfx-arm64, para reproduzir de fato.
2. Teste no kernel sem CONFIG_COMPAT (`tools/wavebox/kernel/try.sh root@IP <modo>`, com aviso, é um boot).
3. Descobrir qual preset estoura 1333 µs de CPU (26 casos acima).
4. Sessão longa (horas) com áudio real e cadeia cheia.
