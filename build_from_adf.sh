#!/bin/bash
# One step from your own Walker disks to walker.exe:
#   ./build_from_adf.sh disk1.adf [disk2.adf disk3.adf]      (or a folder with the ADFs / the extracted files)
# 1. tools/prepare.py reads the disks, checks the game files and unpacks them (data/ and raw/)
# 2. build.sh runs the recompiler on them and compiles the port into $WALKER_OUT
set -e
cd "$(dirname "$0")"
if [ $# -lt 1 ]; then echo "usage: $0 <disk1.adf> [disk2.adf disk3.adf] | <folder>"; exit 1; fi
export PATH=/c/msys64/mingw64/bin:$PATH
if [ -x venv/Scripts/python.exe ]; then PY=venv/Scripts/python.exe; elif command -v python3 >/dev/null; then PY=python3; else PY=python; fi
"$PY" -I tools/prepare.py "$@"
./build.sh
