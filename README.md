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

The repository holds only the hand-written source. The generated C code
(`gen_all/`) is produced from the original game files by the recompiler, so a
build needs those files in place first.

```sh
./build.sh              # run the recompiler, then compile
./build.sh --no-recomp  # compile only (gen_all/ already present)
```

The output goes to `D:\ai\compiled\Walker Amiga\` (change with `WALKER_OUT`).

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
