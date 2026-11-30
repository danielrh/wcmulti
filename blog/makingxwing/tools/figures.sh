#!/bin/bash
# The X-Wing post's pictures from capture.sh's runs, into the post's folder (.gitignore keeps them out of the
# repository; publish.sh copies them to the site).  The frame numbers are the ones the post shows.
#
#   tools/figures.sh CAPTURES [POSTDIR]
set -e
C=$(realpath "${1:?usage: figures.sh CAPTURES [POSTDIR]}"); T=$(dirname "$(realpath "$0")"); D=$(realpath "${2:-$T/..}")
G="$T/../../tools/makegif.py"
py() { python3 -P "$@"; }
up=$(mktemp -d)       # (the game's own 320x200 frames, each pixel four, beside the 640x400 ones)
py - "$C" "$up" <<'PY'
import sys, glob, os
from PIL import Image
c, up = sys.argv[1:3]
for run in ('trench-b', 'dive-b'):
    os.makedirs(f'{up}/{run}', exist_ok=True)
    for p in glob.glob(f'{c}/{run}/b*.ppm'):
        Image.open(p).resize((640, 400), Image.NEAREST).save(f'{up}/{run}/{os.path.basename(p)}')
PY
export DIGITS=5 FRAME_MS=15.87 DELTA=1          # (X-Wing's frame numbers; its 63 frames a second; still parts free)
for L in wide tall; do
  py "$G" "$D/compare-$L.gif" $L 64 392 2 0,0,640,400 1 "THE GAME'S OWN 320x200=$up/dive-b/b" "640x400=$C/dive-a/a"
  py "$G" "$D/trench-$L.gif" $L 250 450 2 0,0,640,400 1 "THE GAME'S OWN 320x200=$up/trench-b/b" "640x400=$C/trench-a/a"
done
rm -rf "$up"
py "$T/flip.py" "$D/flip.gif" "$C/dive-b/b00150.ppm" "$C/dive-a/a00150.ppm"
py "$T/share.py" "$D/img-share.jpg" "$C/dive-b/b00150.ppm" "$C/dive-a/a00150.ppm"
py "$T/zoompair.py" "$D/zoom-stars.png" "$C/trench-b/b00400.ppm" "$C/trench-a/a00400.ppm" 160,4,360,104 2
py "$T/zoompair.py" "$D/zoom-sight.png" "$C/trench-b/b00400.ppm" "$C/trench-a/a00400.ppm" 270,112,370,187 4
py "$T/zoompair.py" "$D/zoom-edge.png" "$C/trench-b/b00400.ppm" "$C/trench-a/a00400.ppm" 540,215,640,290 4
py "$T/layers.py" "$C/tlay/T" "$D"
echo "figures in $D (the related post's thumbnail tf-coop-thumb.webp is the TIE post's)"
