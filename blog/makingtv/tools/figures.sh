#!/bin/bash
# The Terminal Velocity post's pictures and clips from capture.sh's recordings, into the post's folder (where
# .gitignore keeps them out of the repository; publish.sh copies them to the site), and its charts into index.html.
# The seconds are those of the first machine named (its key script's: since its boot) and are the moments the post
# shows; the other machine's moment is the same wall-clock moment.
#
#   tools/figures.sh CAPTURES [POSTDIR]
set -e
C=$(realpath "${1:?usage: figures.sh CAPTURES [POSTDIR]}"); T=$(dirname "$(realpath "$0")"); D=$(realpath "${2:-$T/..}")
py() { nice -n 10 python3 -P "$@"; }
DH=$C/duo/hlab; DG=$C/duo/glab; TH=$C/tunnel/hlab; TG=$C/tunnel/glab
two() {  # name from to first-label=dir second-label=dir: both layouts (the tall one at 3/4 size) and a poster each
  py "$T/clips.py" video "$D/$1-wide.mp4" wide $2 $3 "$4" "$5"
  py "$T/clips.py" video "$D/$1-tall.mp4" tall $2 $3 "$4" "$5" --scale 0.75
}
# the wingmen over the base (each bracketed on the other's screen at times); the bunker blown on both screens
two hero 87.5 94 "HOST'S SCREEN=$DH" "GUEST'S SCREEN=$DG"
two bunker 72.5 79 "HOST'S SCREEN=$DH" "GUEST'S SCREEN=$DG"
# the tunnel: the guest's screen first (the host ahead, diving into the mouth, inside)
two tunnel 123 134 "GUEST'S SCREEN=$TG" "HOST'S SCREEN=$TH"
# the host's afterburner on the guest's screen (the guest's own seconds), the top left of the picture at 2x
py "$T/clips.py" video "$D/burn.mp4" wide 82.4 85.6 "GUEST'S SCREEN (2x)=$DG" --crop 0,100,480,400 --scale 2
# the owners from above (the host's log), the pilots splitting up and coming back
py "$T/owners.py" "$C/duo/host/run.err" "$D/owners.mp4" 138 186
# stills: the guest's stage card (its game told the level and the host), the host bracketed close (the emulator's
# own overlay: !frame), the boss bars, the routine map, the shadow masks
py -c "from PIL import Image; Image.open('$C/tunnel/guest/wait2.ppm').save('$D/wait.png')"
py -c "from PIL import Image; Image.open('$C/duo/guest/g104.ppm').save('$D/marker.png')"
py "$T/boss.py" "$C/boss/host/h136.ppm" "$C/boss/guest/g136.ppm" "$D/boss.png"
py "$T/spanmap.py" "$C/spans/s72" "$C"
cp "$C/s72-frame.png" "$D/span-frame.png"; cp "$C/s72-paint.png" "$D/span-paint.png"
py "$T/masks.py" "$D/masks.png" "$C/duo/host/fight-mask.pgm" "$C/duo/host/far-mask.pgm" "$C/shadows/pentium/chase-mask.pgm" \
   "$C/shadows/pentium/chase2-mask.pgm" "$C/shadows/486/chase-mask.pgm"
# the share image: both screens at the bunker
py "$T/clips.py" still "$C/share-src.png" wide 75.6 "HOST'S SCREEN=$DH" "GUEST'S SCREEN=$DG"
py "$T/share.py" "$C/share-src.png" "$D/img-share.jpg"
SMOOTH="119 122.5" py "$T/charts.py" "$D/index.html" "$C"
echo "figures in $D (the related posts' thumbnails are made by hand)"
