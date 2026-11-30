#!/bin/bash
# The X-Wing post's captures.  A pair is the same flight flown twice by native runs: A at 640x400, B with the game's own
# 320x200 (WCNET_TIE640=0), both booted at the same clock (WCNET_BOOTCLOCK: the same random numbers) with cycles enough
# to hold the game's frame cap, both recording every game frame (!xwrec), so the frames pair by the game's own number.
# A flight where other craft fly freely may not pair: the convoy's freighter, let go, was elsewhere in B within a second
# (the AI's choices follow something the 640x400 picture changes); our own steering over the Death Star pairs.
# Needs a native build with !xwrec and !t640layers, the game (XWDIR, default ~/dev/dosbox3d/xwingcd/XWING, and the CD
# image XWISO, default ~/dev/dosbox3d/xwingcd/xwing.iso).  Each run waits for an idle machine (blog/tools/idlegate.sh).
#
#   tools/capture.sh OUT    -> OUT/trench-{a,b}, OUT/dive-{a,b}, OUT/tlay
set -e
OUT=$(realpath -m "${1:?usage: capture.sh OUT}")
T=$(dirname "$(realpath "$0")"); ROOT=$(cd "$T" && git rev-parse --show-toplevel); GATE=$T/../../tools/idlegate.sh
TRENCH='WCNET_XW_MISSION=\mission\t5h6mb.xwi'

# run NAME CYCLES "ENV" "KEY SCRIPT" DONE-PATTERN: one run, ended once its log says DONE-PATTERN
run() {
  local name=$1 cyc=$2 env=$3 keys=$4 done=$5
  mkdir -p "$OUT/$name"
  ( cd "$ROOT" && "$GATE" env OUT="$OUT/$name" FRESH=1 CYCLES=$cyc ENV="WCNET_BOOTCLOCK=12:00:00 $env" \
      scripts/xwrun.sh 900 "$keys" > "$OUT/$name.log" 2>&1 ) &
  local w=$!
  while ! grep -aq "$done" "$OUT/$name/run.err" 2>/dev/null; do sleep 5; kill -0 $w 2>/dev/null || break; done
  sleep 2
  for p in $(pgrep -x dosbox); do tr '\0' ' ' < /proc/$p/cmdline | grep -q "$OUT/$name/xw.conf" && kill -9 $p; done
  wait $w || true
  echo "$name: $(ls "$OUT/$name" | grep -c '\.ppm$') pictures"
}

# the Death Star: a B-wing over the surface (Historical Combat), flight frames 1-450
for k in a b; do
  run trench-$k 60000 "$TRENCH $([ $k = b ] && echo WCNET_TIE640=0)" "trench,131:!xwrec=450:$k" "xwrec done"
done
# the Death Star again: turned left, dived, turned right (150,000 cycles: both hold the frame cap), frames 64-393
for k in a b; do
  run dive-$k 150000 "$TRENCH $([ $k = b ] && echo WCNET_TIE640=0)" \
      "trench,121:wait,1:!xwrec=330:$k,1.5:+left,3:-left,3.1:+up,3.9:-up,4.0:+right,5.4:-right" "xwrec done"
done
# the 640x400 picture's layers over the Death Star (3, 5 and 7 s into the flight)
run tlay 60000 "$TRENCH" "trench,121:wait,3:!t640layers=T,5:!t640layers=U,7:!t640layers=V" "layers written to .*V-"
