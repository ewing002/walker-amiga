#!/bin/bash
# Build the native Walker port. Output (exe + SDL2.dll + game data) goes to D:\ai\compiled\Walker Amiga\
set -e
cd "$(dirname "$0")"
export PATH=/c/msys64/mingw64/bin:$PATH
OUT="${WALKER_OUT:-/d/ai/compiled/Walker Amiga}"
# The game data comes from your own copy of Walker: run  tools/prepare.py <disk1.adf> ...  once first
# (or use build_from_adf.sh, which does both). It fills data/ and raw/ in this folder.
DATA="${WALKER_DATA:-$(pwd)/data}"
if [ -x venv/Scripts/python.exe ]; then PY=venv/Scripts/python.exe; elif command -v python3 >/dev/null; then PY=python3; else PY=python; fi
if [ ! -f "$DATA/gmanager.ppp" ] || [ ! -f raw/gmanager.ppp.bin ]; then
  echo "game data not found: run  $PY tools/prepare.py <disk1.adf> [disk2.adf disk3.adf]  first (see README.md)"; exit 1
fi
mkdir -p build
UNITS="gm gameover logo frontend nwalker ends speech nwlev1 nwlev2 nwlev3 nwlev4"
# entry points found while playing the released build (learned_entries.txt next to walker.exe)
PLAYED="$OUT/learned_entries.txt"
if [ -s "$PLAYED" ]; then
  cat tools/recomp/entries_learned.txt "$PLAYED" | sort -u > build/entries_merged.txt
  mv build/entries_merged.txt tools/recomp/entries_learned.txt
  mv "$PLAYED" build/learned_entries.merged     # already merged above; not part of the release
  echo "merged entry points found while playing"
fi
if [ "$1" != "--no-recomp" ]; then
  "$PY" tools/recomp/recomp.py --out gen_all $UNITS
fi
mkdir -p build/obj "$OUT"
CF="-O2 -Isrc -Isrc/rt -I/c/msys64/mingw64/include"
GF="-O1 -Isrc/rt -Wno-unused-label -Wno-unused-variable -Wno-unused-but-set-variable"
objs=""
for u in $UNITS; do
  o=build/obj/gen_$u.o
  if [ ! -f $o ] || [ gen_all/$u.c -nt $o ] || [ src/rt/rt.h -nt $o ]; then
    echo "cc gen_all/$u.c"; gcc $GF -c gen_all/$u.c -o $o
  fi
  objs="$objs $o"
done
for s in src/main.c src/hw.c src/display.c src/blitter.c src/audio.c src/native_gm.c src/input.c src/rnc.c src/state.c src/crt.c src/rt/cpu.c; do
  o=build/obj/$(basename $s .c).o
  gcc $CF -Wall -c $s -o $o
  objs="$objs $o"
done
gcc -o "$OUT/walker.exe" $objs -L/c/msys64/mingw64/lib -lmingw32 -lSDL2main -lSDL2 -static-libgcc -Wl,--disable-dynamicbase,--disable-high-entropy-va
gcc -O2 -mwindows -o "$OUT/Walker Launcher.exe" src/launcher.c -static-libgcc -lcomctl32 -lcomdlg32
cp -u /c/msys64/mingw64/bin/SDL2.dll "$OUT/"
mkdir -p "$OUT/data"
for f in $(cut -d" " -f1 tools/rnc_keys.txt); do cp -u "$DATA/$f" "$OUT/data/"; done   # only the game files the port reads
echo "built: $OUT/walker.exe"
