#!/bin/bash
# Level 1 (Easy): walk left, and every 120 frames lock on to a target (RMB) and fire a short burst.
FRAMES=${1:-20000}
args="--press 3450:LMB:15 --press 3800:F1:10 --press 4250:0x31:$((FRAMES-4300))"
f=4300
while [ $f -lt $FRAMES ]; do
  args="$args --press $f:RMB:8 --press $((f+15)):LMB:35"
  f=$((f+120))
done
# the intro now runs at the original (cycle-timed) speed: the "press fire" screen comes ~300 frames later
echo $args | awk -v SHIFT=${SHIFT:-300} -f "$(dirname "$0")/shift.awk"
