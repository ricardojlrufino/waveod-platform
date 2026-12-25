# Own firmware interface on the GP-150: navigation (2026-12-07)

Usability plan, written before the code. Base: waveOD's flow (`docs/controls.md`), with the PARA encoder in place of
touch (owner's decision, 2026-12-07).

**Change (owner, 2026-12-12), overrides what follows:** the preset is the **number** and A–D are the **scenes** (button
`C1`..`C4`); the footswitches step from number to number; the editor shows the whole chain (IN → 6 → 6 → OUT), the
selected block filled, the bar ON / model / SERIES · n / EDIT and three parameters with `<` `>` arrows (the pages are of
the parameters).

**Change (2026-12-14): free chain.** Any of the 12 places takes a block of any menu, several of one too; a click on a
free place opens the models screen, where E1 goes through the menus (stage 8 of the plan).

**Change (owner, 2026-12-14):** on the edit screen, a click on a block takes the highlight to its controls, and **BACK
from the controls goes back to that block** in the chain; BACK from the chain or the top bar goes home.

**Change (owner, 2026-12-15):** on the edit screen footswitch A navigates as B does: A the previous block of the chain,
B the next one. A no longer switches the block on / off there (E0 on the ON button does); on the models screen and the
full editor it still does, and while a block is picked up it still deletes it.

**Proposals of 2026-12-12, made without the owner (to confirm):** menu (CHAIN, TUNER, PRESETS, CONTROLS, GLOBAL); stomp
with each footswitch's blocks chosen in CONTROLS; full editor in EDIT ^; a short A + B opens the tuner and A + B for 1 s
still enters update mode. Details in [roadmap.md](roadmap.md), stages 5 and 6.

## Controls

| Control | Name here | On waveOD (QME-200) | On the GP-150 |
|---|---|---|---|
| PARA encoder, turn / press | **E0** | MENU encoder and the touch screen | highlight and click |
| 3 knobs under the screen | **E1 E2 E3** | knobs 1–3 | the three values at the bottom |
| VOL | VOL | MASTER | output volume |
| BACK | BACK | EXIT | go back |
| SAVE, GLOBAL, DRUM | | same | same |
| EDIT | | (none) | opens the chain, as on the original |
| BT | | (none) | turns Bluetooth on/off (see "Bluetooth") |
| Footswitches A, B | | A–D and bank −/+ | see "Footswitches" |
| (none) | | EFX, CTRL, EXP | E0 held and items on the screen |

## Rules for every screen

1. **Turning E0 moves the highlight** over the clickable items, in reading order. Exactly one item is always
   highlighted, with a white frame. Coming back to a screen, the highlight returns to the same item.
2. **Pressing E0 is the touch**: open, choose, confirm.
3. **Holding E0 (0.5 s) is the long touch**: turns the highlighted block on/off; in the chain, picks the block up to move
   it. A bar fills while held; releasing early cancels.
4. **BACK goes up one level**; held, it goes to the home screen.
5. **E1–E3 change the three active values directly**, with no press. In the editor the parameters show in two rows of
   three, as in waveOD: the active row has the blue bar; E0 on the other row and a press makes it active. More than six:
   pages.
6. **Nothing is deleted with a single press**: to remove a block, pick it up (hold E0) and step on footswitch A, with the
   red LED lit (owner, 2026-12-12; before it was a trash can).
7. Turning a value shows the number at once; nothing asks for confirmation except saving.

## Screens

**Change (owner, 2026-12-12):** "block editing" and "chain" are **one screen** (chain strip on top, block below, opened
by EDIT, no back arrow), and the chain on the home screen is only shown, without navigation. It overrides the table.

| Screen | For | Highlight items (E0) | E1–E3 |
|---|---|---|---|
| Home (preset) | playing | preset name, each block, menu | three quick knobs of the preset |
| Block editing | adjusting an effect | model name, on/off, `‹ ›` | block parameters |
| Models | changing the effect | the block's models (loads and is heard at once); click confirms, BACK restores | block / type / model |
| Chain | building | input, 12 slots, split / merge | parameters of the highlighted block |
| Preset list | finding a preset | the presets (turning scrolls) | bank |
| Menu | going elsewhere | chain, tuner, presets, controls, global | — |
| Save | writing | destination, name, save | destination / bank |

Drawn at 320×240, following waveOD's screens closely (home, editing and chain). The thin white frame is E0's highlight;
the mode icon (house) is white.

**Accent colour: blue** (`#4C8DFF`) in place of waveOD's amber. Effect category colours as in waveOD. Small letters in
semibold with spacing and smoothed corners (anti-aliasing), as LVGL does: no bitmap font on final screens.

The approved drawing is kept outside git: `.local/gp150/ui_navigation.png` (its texts are in Portuguese).

Example: turn E0 to DRV and hold to turn the distortion on; press to open the editor; E1–E3 adjust; press the model name
to open the list; then BACK closes the list, BACK again goes back to the block in the chain, and once more home.

## Footswitches

With two switches waveOD's four-switch scheme does not fit. Proposal, keeping the habit of the original GP-150:

| Mode | A | B | A+B |
|---|---|---|---|
| Preset | previous | next | tuner |
| Stomp | toggles what is assigned to A | what is assigned to B | tuner |
| Scenes | the scene before | the next scene | tuner |

Holding A / B is the preset before / after, in every mode. **Holding E0 (PARA) on the home screen goes to the next mode**
(preset, stomp, scenes; owner, 2026-12-24, it was B held), and BACK there goes from stomp or scene mode back to preset.
Each mode has its colour (the mode button and the line above the panel): preset white, stomp amber, scenes purple.

**Scene mode (2026-12-24, to be confirmed by the owner on the pedal):** the home screen shows four cards, A to D, each
with a mark per block it has on, in the chain's colours; A and B step through the scenes and go around, so any scene is
at most two presses away. E0 on a card picks it. A MIDI controller changes mode with a link to the function MODE or CC 31
(0 preset, 1 stomp, 2 scenes, above: the next), and picks a scene with CC 30. The home bar has the DSP load where the
scene button was; on the edit screen the second button is a pencil (it still goes home).

Today A+B for 1 s goes back to update mode. It stays while this is test firmware; later it moves to an item in GLOBAL
(the power-on rescue, A+B+PARA, belongs to the bootloader and does not change).

## Suggested order

1. Home screen and block editing, with the highlight and rules 1–5, on the four effects of the time.
2. Models (the factory library).
3. Chain (more than one effect at once: depends on the audio engine, not only on the screen).
4. Presets and saving (needs the storage place decided).
5. Menu, global, tuner.

Each stage: 320×240 drawing in the emulator, the owner's ok, flash.

## Owner's decisions (2026-12-07)

- Footswitches as in the table above.
- EDIT opens the chain.
- BT turns Bluetooth on and off.

## Bluetooth

Since `s13` the BT key turns the radio on and off. The Bluetooth sign sits where the save button was (home and editor),
without focus (owner, 2026-12-12): dim = off, grey = requested, blue = on, green = connected
([bluetooth.md](bluetooth.md)). SAVE is the key only.

## Open

- waveOD's screens are LVGL for 480×272 and have to be redrawn for this pedal.
