# Walker (Amiga) — native port

A native PC port of *Walker* (DMA Design / Psygnosis, Amiga, 1993).

The original 68000 code is translated statically into C (`tools/recomp/`), and the
Amiga hardware (Paula audio, Copper, Blitter, Denise graphics) is emulated natively
in C with no CPU emulation at run time. Output goes to a window through SDL2.

## Features

- Window or fullscreen, with whole-number scaling, bilinear and sharp-bilinear filters
- Screen effects: scanlines, CRT, curved CRT (adjustable darkness and curvature)
- Save and load anywhere (F6 / F7), with a snapshot of the game's stack and memory
- Keyboard, mouse and gamepad controls, rebindable keys, adjustable gunsight and stick sensitivity
- Win32 launcher (`Walker Launcher.exe`) with an auto-start countdown

## Requirements

- Windows, MSYS2 with the MinGW-w64 toolchain and SDL2 (`mingw-w64-x86_64-SDL2`)
- Python 3 (for the recompiler)
- The original *Walker* data files (not included in this repository)

## Building

The repository holds only the hand-written source. The game data and the
generated C code (`gen_all/`) come from your own copy of the game: nothing of
it is distributed here, and the exe is built on your machine.

### Easiest: Windows, nothing to install

1. Clone or download this repository and double-click **`Walker.bat`**.
2. On the first run it asks, then downloads the build tools into `toolchain/` (about 300 MB, once;
   each file is checked against a fixed SHA-256; nothing is installed into Windows, deleting the
   folder removes them): WinLibs gcc 16.2.0, SDL2 2.32.10 (MinGW) and Python 3.12.10 (embeddable).
3. It builds the launcher (`game/Walker Launcher.exe`) and opens it.
4. In the launcher press **"Choose your Walker disks and build the game ..."** and pick your three
   ADF files (or a zip holding them). The launcher unpacks them, translates and compiles the game
   (a few minutes, with a progress line) and then enables **Start**.

The finished game is in `game/`. Once the game has started and kept running for 10 seconds, the build leftovers
(`toolchain/`, `build/`, `gen_all/`, `raw/`, `data/`) are deleted automatically; a rebuild (delete `game/walker.exe`,
then `Walker.bat`) downloads the tools again.

### From a shell (MSYS2 / any gcc)

```sh
./build_from_adf.sh disk1.adf disk2.adf disk3.adf   # one step: data -> recompiler -> exe
```

(`tools/build.py` does the same without bash: `python tools/build.py --disks <adf|zip|folder>...`.)

The input can be the three ADF disk images (or a .zip holding them, even a whole
collection of releases: the one matching the known release is picked), a folder, or the
extracted game files (for example the `data` folder of the WHDLoad
installation by Codetapper). It does two things:

1. `tools/prepare.py` reads the disks (`tools/adf.py`, standard OFS/FFS disks
   only), collects the 25 game files, checks their RNC CRCs, copies them to
   `data/` and unpacks them to `raw/`. It also compares them with
   `tools/known_files.txt` (SHA-256 of the release this port was written for:
   Walker 1993, 3 disks) and warns if your copy differs.
2. `build.sh` runs the recompiler on `raw/` and compiles the port.

```sh
./build.sh              # recompile + compile (data/ and raw/ already prepared)
./build.sh --no-recomp  # compile only (gen_all/ already present)
python tools/test_adf.py <folder with files>   # self-test of the ADF reader
```

The output goes to `D:\ai\compiled\Walker Amiga\` (change with `WALKER_OUT`).
If your disks use a custom track format, they hold no readable files; use the
WHDLoad `data` folder instead.

## Layout

| Path | Contents |
|------|----------|
| `src/` | Runtime: hardware (`hw.c`, `display.c`, `blitter.c`, `audio.c`), game glue (`native_gm.c`), input, save states (`state.c`), display effects (`crt.c`), launcher (`launcher.c`), `main.c` |
| `src/rt/` | 68k runtime support for the generated code |
| `tools/recomp/` | Static 68k-to-C recompiler |
| `tools/` | Analysis and test helpers |
| `PLAN.md` | Development notes and decisions (Hungarian) |
| `HANDOFF.md` | Notes on the original game files |

## Controls

See the in-game summary in the launcher or `README.txt` in the build folder.
Main keys: F6 save, F7 load, F8 filter, Shift+F8 screen effect, F9 cheats, F11 fullscreen.

## Legal

This repository contains no code or data from the original game. Running the
port requires your own legally obtained copy of *Walker*.

## Known good disk images

`tools/known_adfs.txt` lists the CRC32 and SHA-256 of the three disk images this port was developed with
(Walker 1993, Psygnosis, Fairlight crack; disk 3 is the `[a]` dump, the other disk 3 dump is damaged in
`game/ends.ppc`). `prepare.py` prints whether your disks match. Trainer versions are rejected.

| Disk | CRC32 |
|------|-------|
| 1 of 3 | `e55670ec` |
| 2 of 3 | `22796c17` |
| 3 of 3 `[a]` | `64844d77` |
