#!/bin/bash
# Debug build that reports writes into recompiled code (self-modifying code detector).
# Output: build/smc/walker_smc.exe (not for the compiled folder).
set -e
cd "$(dirname "$0")"
export PATH=/c/msys64/mingw64/bin:$PATH
mkdir -p build/smc
objs=""
for f in gen_all/*.c src/main.c src/hw.c src/display.c src/blitter.c src/audio.c src/native_gm.c src/input.c src/rnc.c src/state.c src/crt.c src/rt/cpu.c; do
  o=build/smc/$(basename $f .c)_$(basename $(dirname $f)).o
  gcc -O1 -w -DRT_SMC -Isrc -Isrc/rt -c $f -o $o
  objs="$objs $o"
done
gcc -o build/smc/walker_smc.exe $objs -L/c/msys64/mingw64/lib -lmingw32 -lSDL2main -lSDL2 -Wl,--disable-dynamicbase,--disable-high-entropy-va
cp -u /c/msys64/mingw64/bin/SDL2.dll build/smc/
echo built build/smc/walker_smc.exe
