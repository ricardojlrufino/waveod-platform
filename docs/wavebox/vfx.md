# Efeitos VFX na wavebox (vfx-arm64)

A wavebox roda o `waveod-arm64` em 64 bits, e os efeitos VFX da GP-150 são código ARM de 32 bits ligado aos endereços da pedaleira:
não rodam aqui. Por isso existe um alvo próprio no SDK, **`vfx-arm64`**: o mesmo efeito em C, compilado para aarch64, no
mesmo container VFX (alvo `vfx-arm64`, ABI 1). A loja do painel baixa essa versão, o painel a envia à box pelo cabo,
e o `waveod-arm64` a carrega.

## O caminho

1. **Compilar.** No SDK (`tonefx-vfx-effects-sdk`), acrescente o alvo ao manifesto do efeito e compile e teste:

   ```sh
   # effects/NOME/manifest.json:  "targets": { ..., "vfx-arm64": { "cost": 5 } }
   vfx-sdk build NOME --target vfx-arm64
   vfx-sdk test NOME --target vfx-arm64      # o aarch64 sob qemu-aarch64-static contra o PC, bit a bit
   ```

   Os efeitos de `tonefx-vfx-oss-effects` que já têm o alvo: os exemplos, os ports `mod-*` e `itg-drop-tight` (GPL) e os
   `waveod-*` que não precisam de `background` e não são só de 44,1 kHz.
2. **Publicar.** `vfx-sdk download` e `vfx-sdk publish --target vfx-arm64` (ver `docs/porting.md` do SDK): o site guarda
   a versão em `ports.vfx-arm64.file`. Quem aprova é um administrador do site.
3. **Instalar.** No painel (firmware `cabo`), em qualquer bloco, o primeiro item da lista é **+ Efeito VFX**: a vitrine mostra os
   efeitos que têm versão `vfx-arm64` quando a box é o `waveod-arm64`, e os da GP-150 quando é uma pedaleira. INSTALAR baixa o
   arquivo, envia (em partes de até 7980 bytes, como para a GP-150) e reinicia o `waveod`, que lê os slots de novo.
4. O efeito entra na lista do seu bloco depois dos modelos de fábrica (em AMP, depois das capturas NAM), com o tipo "VFX".

## Efeitos da GP-150 (conversão na box)

Um efeito que só tem a versão `gp150` também aparece na vitrine da box. O painel baixa essa versão e a envia como sempre; o
`waveod-arm64` guarda o container nos slots como veio e, **ao receber o pedido de reiniciar que o painel manda sozinho** (ou ao iniciar:
`vfx_init`), converte e lista o efeito **sem reiniciar** (`fx_reload` em `a64_fx.c` -> `vfx_refresh` -> `vfx_native_convert`), roda
`a64/a64convert.py` (tradutor Thumb-2 + VFP -> AArch64, o mesmo dos 160 módulos de fábrica) e usa o container `vfx-arm64` gerado.
O resultado fica em `a64cache/` (CRC e tamanho do container): só um efeito novo é convertido, 1 a 3 s cada, e um efeito que o
tradutor recusa fica de fora (mensagem no log). Precisa de `python3-capstone` e `binutils` na box (o `install-box.sh` instala).
O áudio não para. Reinstalar um efeito que já está na lista (mesmo bloco e identificador, outro conteúdo) também vale sem reiniciar:
`vfx_refresh` guarda a nova cópia como versão mais nova (`vfx_older`), `fx_reload` troca a entrada na mesma posição da lista (os presets
continuam apontando para ela) e recarrega os blocos que a rodam (`replace_native`); botões novos de uma versão com mais botões
começam no padrão. A versão antiga e o seu registro ficam na memória até o próximo start, e cada reinstalação gasta uma entrada
das 192 e o espaço da cópia: se acabarem, o efeito fica de fora (mensagem no log) até reiniciar. Limite: remover um efeito só vale no
próximo start. Se a versão nova for instalada num slot livre e a antiga continuar em outro, no próximo start vale a que estiver no
primeiro slot.

Medido em 2026-12-18 na box: os 160 módulos de fábrica convertidos por `a64convert.py` saíram idênticos byte a byte aos `.va64`
da release (211 s no total); 4 efeitos instalados num store de teste foram convertidos no start e usaram o cache no seguinte
(22 s -> 4 s). Não testado: instalar pelo painel com a loja, e o som de um módulo convertido.

## Sem o painel

```sh
# na box, com o waveod parado ou não: o arquivo é o da loja de dados (data/vfx-arm64-store)
python3 tools/wavebox/vfx-install.py data/vfx-arm64-store EFEITO.vfx ...      # --list, --remove 0xID
waveod restart
WAVEOD_VFX_BENCH=1 ./waveod-arm64 --store data/vfx-arm64-store --import        # tempo de cada efeito instalado, sem abrir o áudio
```

## O que é

Um efeito é código nativo, carregado na memória do `waveod-arm64` e chamado pela thread de áudio: **tem todos os direitos do processo**.
Instale só o que você confia. A imagem é um objeto compartilhado sem importações, achatado pelo empacotador; o carregador
(`src/platform/linux/a64load.[ch]`, cópia do que está no SDK) mapeia a memória, copia, soma a base nas relocações e chama
`Init` e `Process` (a mesma forma do adaptador vfx1). O formato do registro está no topo de
`tonefx-vfx-effects-sdk/src/targets/vfx-arm64/pack.py`.

No `waveod-arm64` (`-DVFX_NATIVE`) o `engine/gp150/vfx.c` troca só duas coisas: o alvo do container (`vfx-arm64`) e a conferência do
registro (`vfx_native_check`, em `a64_fx.c`, que usa `a64_check`). Os slots, as partes e os comandos são os de sempre.

## Medido em 2026-12-18, na box

36 efeitos instalados, carregados e rodados 4000 blocos cada (bancada de `WAVEOD_VFX_BENCH`): saída finita em todos, tempo médio de 1 a 120 µs
por bloco de 1333 µs (o pior, Drop HD, 119 µs). O som não foi comparado de ouvido, e a instalação pelo painel não foi
testada com a loja.

## Limites

- Sem `background` (seis circuitos do waveod, `waveod-dark-muff` e afins, ainda não vêm).
- Um efeito feito só para 44,1 kHz não compila para a box (que roda a 48 kHz).
- O container tem no máximo 32000 bytes (8 partes).
- O custo (`cost`) que o painel mostra é o do manifesto, que vem da medição acima com 3 vezes de folga.
