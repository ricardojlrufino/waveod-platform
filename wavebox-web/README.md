# wavebox-web

The web editor of the GP-150, the wavebox and waveod-desktop. It is a page with no Python behind it: waveOD Studio's interface, from
waveOD's own folder, over a client of the pedals' protocol written in TypeScript.

    npm ci                          # Node.js 22+; also installs the packages of waveOD's interface, in its folder
    npm run dev                     # the page on http://localhost:5173 (another port: npm run dev -- --port 1234)
    npm run build                   # the page, in build/web
    npm run build:desktop           # the page waveod-desktop serves, in WEB_OUT_DIR (build/desktop if not given); WEB_ASSETS_DIR adds files
    npm test && npm run check       # the tests and the types
    python3 package.py              # the ZIP to publish: see Publishing
    npm run golden                  # the tests' reference files again, from waveOD's Python: at every waveOD release

waveOD's tree is `../waveod`, or `WAVEOD_DIR` (`npm run check` takes only the folder beside).

| Here | What |
|---|---|
| `src/transport`, `src/proto` | the client: Web MIDI, Web Bluetooth and WebSocket; the protocol and the file formats |
| `src/backend.ts` | the client as the interface's `Backend` |
| `src/HostScreen.svelte`, `FilePicker.svelte` | waveod-desktop's Audio and files screen |
| `src/VfxScreen.svelte`, `hub.svelte.ts`, `market.svelte.ts` | the VFX screen, and what it reads of ToneFX Hub |
| `src/Connect.svelte`, `src/texts.ts` | the choice of a connection, while there is no pedal, and its texts in the interface's languages |
| `src/setup.ts` | gives the three above to the interface, through waveOD's `studio/ui/src/lib/ext.ts` |

The other screens and their texts, the VFX screen's too (`i18n/`), are waveOD's: they are changed there. When a waveOD release
raises Svelte or Vite in `studio/ui/package.json`, raise them here too.

## Connections

The address says what the page talks to. It connects by itself, and tries again every second while there is no answer.

| Address | Talks to | Channel |
|---|---|---|
| `/` | the GP-150 | USB, over Web MIDI |
| `/?midi=NAME` | the same, on a MIDI port with another name | USB, over Web MIDI |
| `/?ws=ws://HOST:PORT` | the wavebox or waveod-desktop | WebSocket |
| `/?demo` | nothing: waveOD's demonstration, a Matribox with made-up data | none |
| `/?demo=ws://127.0.0.1:PORT` | the emulated GP-150, which runs its real firmware | WebSocket |

With more than one, `demo` goes before `midi`, and `midi` before `ws`.

While there is no pedal, the screen that waits for it offers the same without typing an address: **USB** (`/`), **Bluetooth**, and
**WebSocket**, which takes HOST, HOST:PORT (8765 if none) or `ws://HOST:PORT` and opens the page as `/?ws=...`. The last address is
kept in the browser. `/?demo` and the page waveod-desktop serves do not have the choice.

### GP-150 on USB

Connect the pedal and open `/`. The browser asks to allow MIDI devices the first time.

- Chrome, Edge or Opera. The page has to come from `localhost` or from an `https://` address: browsers offer Web MIDI to no other.
- The port is the first one with "GP-150" in its name. `?midi=NAME` takes another name (a regular expression, in any case).
- Close whatever else edits the pedal: waveod Studio, another tab with this page.
- **Browse marketplace**, on the VFX page, opens [ToneFX Hub](https://tonefx-hub.com) in another tab with the GP-150 chosen. The
  store writes the effect to the slot picked there, over the same USB port, and restarts the pedal; this page connects again by
  itself and lists it. Save the preset first: the restart loses what was not saved.
- The pedal needs the [VFX GP-150 firmware](../waveod-gp150/README.gp150.md). Valeton's does not answer this protocol.

### GP-150 on Bluetooth

**It does not edit yet: the pedal's firmware answers only Valeton's Suite protocol over Bluetooth**
(`waveod-gp150/src/board/gp150/bt_suite.c`), not the one this editor speaks. The page connects, waits 4 seconds for an answer and
says so. It has not been tried on a real pedal.

Turn Bluetooth on with the pedal's BT key, choose **Bluetooth**, then **Choose the pedal**: the browser lists `GP-150 BLE`. It has no
address of its own, because a browser opens that list only from a click.

- Chrome, Edge or Opera, from `localhost` or `https://`. Chrome on Linux has it off: turn on "Web Bluetooth" in `chrome://flags`.
- If the link drops, the page tries once more by itself; after that, choose the pedal again.

### waveod-desktop

**Open editor**, in the program's window, opens the page the program serves, with the right address. By hand, or with `npm run dev`:
`/?ws=ws://127.0.0.1:8765`. The program lets in only the pages of this computer, unless it has `--ws-origin`
([desktop.md](../wavebox-desktop/docs/desktop.md)).

The page made by `build:desktop` is the one the program serves: there `/` is `ws://127.0.0.1:8765`, not the GP-150.

### wavebox

Its socket is off until `wavebox` is started with:

    --ws 0.0.0.0:8765 --ws-origin http://localhost:5173

- `--ws PORT` alone listens on the box only; the address in front opens it to the network.
- **There is no password.** `--ws-origin` is the only page let in, written as the browser shows it: `http://`, name and port.
  Always give it when the box listens on the network; without it, any page is let in.

Then open `/?ws=ws://BOX:8765`. This page has not been tried on a box yet: it takes the box for the desktop, so NAM, IRs and
VFX import are not expected to work there ([editor.md](../wavebox/docs/wavebox/editor.md)).

### Without a pedal

`/?demo` needs nothing else. For the emulated GP-150, leave this running in `waveod-gp150/`, then open `/?demo=ws://127.0.0.1:8790`:

    python tools/gp150/web_waveod.py IMAGE.bin build/fw/gp150-min.elf --editor 8790

How to make the image, and what the emulator needs: [its document](../waveod-gp150/docs/gp150/README.md). What is saved there is lost
when it restarts, and only pages of this computer are let in.

### Good to know

- A WebSocket takes one page at a time, and the newest one wins.
- A page on `https://` reaches a `ws://` on this computer or on the network only with the browser's permission for the local network,
  which it asks for (Chrome 159; it calls this deprecated). A page on `http://localhost`, or opened from a file, needs none.

All of them carry the same packets: waveOD's own protocol, group `0xF` (`src/editor/` in waveOD), one SysEx per message, framed by
`src/proto/sysex.ts`. Valeton's Suite protocol is not used.

## Publishing

The site is https://ricardojlrufino.github.io/waveod-studio-web/, served by GitHub Pages from
[a repository](https://github.com/ricardojlrufino/waveod-studio-web) with only the built page. The ZIP of its releases has the same
files, and its page also opens from a file, with no server: `npm run build` makes it one plain script, because browsers do not load
modules from a file. `package.py` puts it together, with `publish/README.md` and the licences.

1. Raise `version` in `package.json` (`npm version --no-git-tag-version 0.2.0`), then `npm test && npm run check`.
2. With a clone of the site's repository in `SITE`: `python3 package.py --site SITE`. It replaces every file there.
3. Look at the page: `python3 -m http.server 8000 -d SITE`, then http://localhost:8000/?demo.
4. In `SITE`: `git add -A && git commit -m v0.2.0 && git push`. Pages takes a minute or two.
5. `gh release create v0.2.0 build/release/waveod-studio-web-v0.2.0.zip -R ricardojlrufino/waveod-studio-web`

## State

Phase 0: the transport interface and the three transports (`src/transport`), the SysEx framing and LZO1X (`src/proto/sysex.ts`,
`lzo.ts`), byte for byte as waveOD's `studio/waveod_studio/usb/htmidi.py`.

Phase 1 (group 0xF, part one): `src/proto/link.ts` (the request / answer round trip: one request at a time, NAK, timeout, retries
for requests that change nothing) and `src/proto/pedal.ts`: info, flash status, meters, presets list, get / put / load / move / copy /
erase, the chain screen (rig, block, catalog, edit) and the GLOBAL settings. Answers keep `protocol.py`'s names.

`src/proto/wvpreset.ts` is the preset format (`wvpreset.py`): decode / encode with unknown chunks kept, name, style, volume, main,
slots, chain, route, scenes and modulators, read and written. `tests/gen_golden_preset.py` decodes 16 presets and applies the same
edits in Python and in TypeScript; the bytes after each edit are compared (`tests/preset.test.ts`).

`src/proto/controls.ts` is the control table (`controls.py`, without its Portuguese texts): the chunk's codec as the firmware reads it
(links it would drop are dropped), the queries (`of`, `group`, `runs`, `inherited`), the editing helpers (`own`, `add`, `remove`,
`set_param`, `set_midi`, `set_simple`) and describe's answer. `Pedal` gained `describe`, `global_controls` and `set_global_controls`.
`tests/gen_golden_controls.py` has 21 raw tables (13 of them with links the firmware drops), the queries, 23 edits and 7 describe answers.

`src/proto/favorites.ts` is the favorites' record and the `.wvfav` file (`favorites.py`), and `Pedal` has the protocol 17 calls: `favorites`,
`favorite_get`, `favorite_put`, `favorite_of`, `favorite_apply` and `apply_record` (the block clipboard). `tests/gen_golden_favorites.py`: 14
records encoded, 23 decoded (broken ones too), 22 files read. One difference from Python: `.wvfav` text is written with JSON.stringify,
so numbers like 1.0 come out as 1 (the same value).

`src/proto/wvlib.ts` is the effect library (`wvlib.py`): a module's descriptor read from its ELF, the library image parsed and packed
(CRC-32 included). `src/proto/irs.ts` reads the user IR and Clone file systems as the firmware lays them out, and packs / unpacks a
slot's samples. There is no ARM toolchain here, so `tests/media_fixtures.py` builds the module ELFs by hand (descriptor, parameters,
relocations) and both sides read them. `Pedal` now has the rest of the group: `clocks`, `lock_test`, `latency_result`,
`measure_latency`, `library_info`, `library`, `write_library`, `clone_names`, `clones`, `write_clone`, `clone_data`, `ir_names`,
`user_irs`, `write_ir`, `rename_ir`, `live`, `controls` (the remote controls), `screen`, `read_flash` and `dump`. The Link can send a
message with the data flag and wait for another command's answer (Clone and IR writes), or send one nobody answers (`rename_ir`).

`npm test` plays the pedal's answers, built field by field by `tests/gen_golden_pedal.py`, to both `protocol.py` and
the TypeScript, and compares the requests sent and what each returns (`npm run golden` makes the vectors again). It already
caught a wrong offset in the move / copy answer. The box's server is tested against this client in `waveod-gp150/tests/web`.

Left of group 0xF: **drums** (`drums.py`, on purpose) and the conversions that make what the slots hold: WAV to a user IR (`irs.py`:
`read_wav`, `resample`, `convert`) and a `.nam` to a Clone capture (`nam.py`), which are step 5's. The Python texts of `Pedal`
(`status_text` of the latency test, the error messages) are English here.

The page-facing helpers that live in `webapp.py` (`table_view`, `table_from` with its checks, `mods_from`'s limits, the key and link
texts) are not ported yet: they belong to the `Backend` adapter (step 5).

## The interface

`src/backend.ts` covers the chain, presets, NAM, IRs and VFX, on the GP-150 and on
[waveod-desktop](../wavebox-desktop/docs/desktop.md) (`?ws=`, or its build). `src/proto/media.ts` turns a `.wav` into a user IR and a `.nam` into a Clone
capture, byte for byte as `irs.py` and `nam.py`.

## Next

2. Drums.
3. Editing over Bluetooth: the page's side is there; the firmware has to answer group `0xF` on that channel, in packets of 128 bytes.
4. Telling the box from the desktop (both are `?ws=`).
5. The rest of the screens in `backend.ts` (controls, global settings, favorites, backup, packs). `pack.py` is not ported.
