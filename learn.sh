#!/bin/bash
# Discover run-time entry points: run the game (optionally with --start), and whenever it stops at
# an unknown computed call target, add it to tools/recomp/entries_learned.txt, recompile, rebuild
# and run again. Usage: ./learn.sh <frames> [extra walker args...]
cd "$(dirname "$0")"
FRAMES=${1:-3000}; shift
L=tools/recomp/entries_learned.txt
touch $L
for it in $(seq 1 40); do
  before=$(wc -l < $L)
  EXE="${WALKER_OUT:-/d/ai/compiled/Walker Amiga}/walker.exe"
  timeout 900 "$EXE" --data "/d/ai/compiled/Walker Amiga/data" --headless --frames $FRAMES --learn $L "$@" > build/learn_run.log 2>&1
  rc=$?
  after=$(wc -l < $L)
  echo "iteration $it: exit $rc, entries $before -> $after"
  if [ $rc -ne 3 ] || [ $after -eq $before ]; then tail -6 build/learn_run.log; break; fi
  ./build.sh > build/learn_build.log 2>&1 || { tail -20 build/learn_build.log; exit 1; }
done
