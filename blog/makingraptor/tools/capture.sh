#!/bin/bash
# The Raptor post's captures: native machines over TCP (scripts/rapnet-duo.sh), every frame of the wave saved by the
# game's own frame number on every machine (!rapshot), so the clips pair exactly and drop nothing.  Run when the
# machine is idle (idlegate.sh) or the other pilot's ship arrives unevenly.  Needs a native build with !raplayers
# (dosbox3d b6179bbd or later) and the shareware unpacked in RAPDIR (default ~/dev/rap).  About 4 minutes each.
#
#   tools/capture.sh OUT [duo|four|both]      -> OUT/duo/{host,guest}, OUT/four/{host,guest,guest2,guest3}
#
# Traps: keys pressed before the wave begins are wiped by Do_Game's KBD_Clear (the wave begins at the host's ~67 s in
# a duo, ~73 s with GUEST_LATE=8; the guests' ~65 s); a held arrow moves ~170 px a second, x 5..282 (282 is under the
# status bar).
set -e
OUT=$(realpath -m "${1:?usage: capture.sh OUT [duo|four|both]}"); WHAT=${2:-both}
ROOT=$(cd "$(dirname "$0")" && git rev-parse --show-toplevel)
DOSBOX=${DOSBOX:-$ROOT/build-native/src/dosbox}
GATE="$(dirname "$(realpath "$0")")/../../tools/idlegate.sh"
shots() { local out=""; for f in $(seq $3 $4); do out="$out,$2:!rapshot=$f:$1$(printf %04d $f)"; done; echo "${out#,}"; }

if [ "$WHAT" != four ]; then
  # two pilots: apart and firing, a few moves, the host's frames 740-900 also layer by layer; the host shot down at 150 s
  HX="68:!rapgod=1,69:+ctrl,69.3:+left,69.6:-left,90:+up,90.6:-up,110:+right,110.3:-right,125:+down,125.6:-down"
  HX="$HX,150:!rapgod=0,150.2:!rapenergy=0,70:!raplayers=740:900:L,$(shots h 68 20 2300)"
  GX="66:!rapgod=1,67:+ctrl,67.3:+right,67.65:-right,95:+up,95.4:-up,115:+right,115.25:-right,$(shots g 66 20 2300)"
  mkdir -p "$OUT/duo"
  # (the run goes on until killed: end it once the host's clock passes 172 s, after the death screen)
  ( while ! grep -aq "Raptor: 17[2-9]\.[0-9]s: " "$OUT/duo/host/run.err" 2>/dev/null; do sleep 5; done
    for p in $(pgrep -x dosbox); do [ "$(readlink /proc/$p/exe)" = "$OUT/duo/dosbox" ] && kill -9 $p; done ) &
  "$GATE" env DOSBOX="$DOSBOX" OUT="$OUT/duo" PORT=${PORT:-7493} CYCLES=40000 "$ROOT/scripts/rapnet-duo.sh" 3000 "$HX" "$GX"
fi
if [ "$WHAT" != duo ]; then
  # four pilots in a diamond, firing; the host waits ~8 s at the ship computer for the guests (its screen there)
  HX="62.5:!shot=hostwait1,74:!rapgod=1,75:+ctrl,75.5:+left,76:-left,$(shots h 75 60 460)"
  GX="66:!rapgod=1,67:+ctrl,67.5:+right,68:-right,$(shots g 67 60 460)"
  G2X="66:!rapgod=1,67:+ctrl,67.5:+up,67.9:-up,67.5:+left,67.75:-left,$(shots k 67 60 460)"
  G3X="66:!rapgod=1,67:+ctrl,67.5:+up,67.9:-up,67.5:+right,67.75:-right,$(shots m 67 60 460)"
  mkdir -p "$OUT/four"
  "$GATE" env DOSBOX="$DOSBOX" G2X="$G2X" G3X="$G3X" PLAYERS=4 GUEST_LATE=8 OUT="$OUT/four" PORT=${PORT4:-7494} CYCLES=40000 \
      "$ROOT/scripts/rapnet-duo.sh" 220 "$HX" "$GX"
fi
