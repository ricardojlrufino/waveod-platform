# One folder per product

**Adopted on 2026-12-25, after a pilot that started from `a94de17`: one repository, this one, with five folders.** Each folder
builds with only the folders it may use, so any of them can become a repository later, when there is a reason to: another
licence, its own releases, other people.

## Layout

```
waveod/            our fork of waveOD: Matribox firmware, shared engine, Studio         uses nothing else
wavebox-web/       the web editor of the GP-150, the box and the desktop                uses waveod
waveod-gp150/      GP-150 firmware, tools, documents                                    uses waveod
wavebox/           Linux / TV box, panel, later hardware and 3D printing                uses waveod-gp150, waveod
wavebox-desktop/   the PC program, on waveOD's engine                                   uses waveod
```

- The three products are edited with `wavebox-web`: the GP-150's web tests use its client, and the desktop serves its page.
- A folder reaches the others by `WAVEOD_DIR`, `GP150_DIR` and `WAVEBOX_WEB_DIR`, by default the folders beside it.
- `python3 check_deps.py` fails when a folder names one it may not use. Its exceptions are listed in it, with reasons.
- What waveOD asks of the desktop is in `waveod/src/platform/ext_host.h`; what its interface takes from `wavebox-web`, in
  `waveod/studio/ui/src/lib/ext.ts`; what the GP-150's engine asks of the box, in `waveod-gp150/src/engine/gp150/fx_host.h`.
- The interface's screens stay in `waveod/studio/ui`, with our changes to them: they are upstream's, and `wavebox-web` compiles
  them from there. Only what upstream does not have moved: the client, the connection and the VFX screen.

## What the pilot showed

| Question | Result |
|---|---|
| Is the code the same after the move? | GP-150, Matribox, desktop and 64-bit wavebox: yes. `wavebox-x32`: one function changed, builds, not run |
| Do the tests still run? | 132218 unit checks and 277 web tests, none failed or skipped; GP-150 emulators and the box under qemu as before |
| Does each folder build with only what it may use? | yes, exported to a separate place |
| Is the web editor the same in `wavebox-web`? | yes: old and new page gave the same screens and answers in a browser, on the desktop and the emulated GP-150 |
| Commits that would touch more than one repository | 50% of 101 (48% with the desktop kept in the fork); measured before `wavebox-web` |

## Taking a waveOD release

`waveod/` is at v0.5.0 with our changes. The next release was rehearsed with v0.6.0, on a local branch that is not published yet:

    git fetch --no-tags https://github.com/zxmarcos/waveod refs/tags/vX.Y.Z
    git merge -X subtree=waveod FETCH_HEAD

There were 5 conflicts, all inside `waveod/`. Afterwards the GP-150 needed 1 line, the wavebox 3 and the desktop 8. Most of the
work was in shared code, and git did not flag it:

- **Matribox firmware does not link:** 2864 bytes too many in ITCM. v0.6.0 alone leaves 296 free; ours is mainly the USB Loop.
- **The web editor had fallen behind the preset format**, and saving would have lost data. Its tests passed, because their
  reference files were old. Run `npm run golden` in `wavebox-web` at every merge, before `npm test`.
- **The desktop** would have run the new Clone engines at the wrong sample rate. No test covers this.
- **Seven of our commands had numbers that v0.6.0 uses**, four of them for its firmware update. On that branch they are
  `0x1F00F02B`-`2D` and `0x1F00F030`-`33`. GP-150 firmware, web editor, box and panel must be updated together.
- The Matribox's update is neither offered nor answered on the GP-150 (emulated) and the desktop. The box was not probed.

That branch started before `wavebox-web`. A trial merge of the two had no conflicts, and its web editor builds and passes its tests.

## Not a GitHub fork, and `waveod/` is not a submodule

- **Fork:** this repository has waveOD's whole history, so the merge above works without one. waveOD is one folder here, and
  GitHub's "Sync fork" does not map its root to a folder. Pull requests to waveOD go from a separate fork.
- **Submodule:** it would have to point to a fork, because we change 120 of waveOD's files, and the conflicts would be the same.
  40 of our 111 commits since v0.5.0 touch waveOD and a product together: each would become two, in two repositories. Worth
  another look when few changes of ours are left in `waveod/`.

## One repository or five

| | One, five folders | Five repositories |
|---|---|---|
| Change to the editor protocol | one commit | one per repository, out of step for a while |
| waveOD release | one merge, every product tested | a merge in the fork, then an update in each product |
| A product stays on an older waveOD | no | yes |
| Separate visibility, licence, releases | no | yes |

To cut a folder out later: split a fresh clone with `git filter-repo`, giving its paths before and after the move so that the
history stays. This was not tried.

## Still to do

1. Build the panel with PlatformIO: its build files changed and `pio` was not available.
2. Workflows: `waveod/.github` does not run from there. Write ours at the root.
3. Try firmware and box programs built from these folders on hardware. Only the web editor has been used with a real pedal, a
   GP-150 over USB: most commands worked, and so did installing an effect from ToneFX Hub.

Before v0.6.0 comes in:

1. Decide about the Matribox: drop the USB Loop from its image, find 2.9 KB, or stop building it.
2. Try that branch on the pedal, the box and the panel.

## Not solved by the layout

- The GP-150 image is Valeton's firmware with our section in it, so publishing it redistributes their code. The same holds for
  the factory modules translated for the box.
- An end user has no way to install it: `flash_pedal.py` needs a USB capture of a real update.
- The GP-150's screen texts are still in waveod's `i18n/`; 116 are missing in German, Spanish and Italian.
- The panel's PC simulator does not link. It did not at `a94de17` either.
