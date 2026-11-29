#!/bin/bash
# Scripted play session on level 1 (Easy): walk left, sweep the gunsight, fire bursts, lock on.
# Prints walker command-line arguments.
args="--press 3450:LMB:15 --press 3800:F1:10 --press 4250:0x31:2600"
f=4300
while [ $f -lt 9000 ]; do
  args="$args --press $f:LMB:40"
  args="$args --move $f:2:-1:60 --move $((f+60)):-2:1:60"
  [ $((f % 900)) -lt 150 ] && args="$args --press $((f+70)):RMB:20"
  f=$((f+150))
done
args="$args --press 6900:0x32:900"
# the intro now runs at the original (cycle-timed) speed: the "press fire" screen comes ~300 frames later
echo $args | awk -v SHIFT=${SHIFT:-300} -f "$(dirname "$0")/shift.awk"
