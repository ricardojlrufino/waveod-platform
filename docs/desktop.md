# waveod-desktop: o motor como programa no PC

O motor da wavebox sem os efeitos de fábrica: **VFX** (alvo `vfx-x86_64` do `tonefx-vfx-effects-sdk`), **NAM** e **IRs do
usuário**, editado por uma página pelo WebSocket (o grupo 0xF, `docs/wavebox/editor.md`). Por enquanto só Linux x86-64.

    cmake --preset desktop && cmake --build --preset desktop          # precisa de libasound2-dev; g++ com C++20
    build/desktop/waveod-desktop --store presets.bin [--nam DIR] [--ir DIR] [--card NOME]

- `--store` é criado na primeira partida. Os presets padrão ainda são os do GP-150: os blocos pegam o primeiro modelo
  de cada lista.
- `--card` é o nome ALSA (`cat /proc/asound/cards`), aberto direto em `hw:`; sem ele não há som. Um servidor de som
  (PipeWire, PulseAudio) que esteja usando a placa impede de abri-la.
- NAM `x.nam` em `--nam DIR` (no bloco AMP; **Full** toca o modelo grande na própria cadeia). IRs `NN-nome.wav`
  (48 kHz) em `--ir DIR`, no bloco CAB.
- VFX, com o programa parado: `python3 tools/wavebox/vfx-install.py presets.bin EFEITO.vfx --desktop`.
- CPU mínima: x86-64-v3 (AVX2). Para outra, `-DWAVEOD_DESKTOP_ARCH=x86-64-v2`.

## WebSocket

Em `127.0.0.1:8765` (`--ws [ADDR:]PORTA`). Como um `.vfx` é código nativo que o programa roda, sem `--ws-origin` só entram
páginas servidas pelo próprio computador (`localhost`, `127.0.0.1`, `[::1]`) e programas que não mandam `Origin`. Uma página
publicada em outro lugar precisa de `--ws-origin https://...`. Não há senha: não abra para a rede sem necessidade.
