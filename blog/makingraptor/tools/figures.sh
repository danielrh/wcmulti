#!/bin/bash
# The Raptor post's pictures from capture.sh's frames, into the post's folder (where .gitignore keeps them out of the
# repository; publish.sh copies them to the site).  The frame numbers are the ones the post shows.
#
#   tools/figures.sh CAPTURES [POSTDIR]
set -e
C=$(realpath "${1:?usage: figures.sh CAPTURES [POSTDIR]}"); T=$(dirname "$(realpath "$0")"); D=$(realpath "${2:-$T/..}")
GLB=${GLB:-$HOME/dev/rap/FILE0001.GLB}
py() { python3 -P "$@"; }
H=$C/duo/host; G=$C/duo/guest; F=$C/four; W=16,0,320,200
py "$T/stills.py" "$T" "$D" "$GLB"                                            # palette.png, ships-8x.png
py -c "from PIL import Image; Image.open('$F/host/hostwait1.ppm').save('$D/wait.png')"
py "$T/../../tools/makegif.py" "$D/four.gif" one 230 295 1 $W 1 "=$F/host/h"
py "$T/../../tools/makegif.py" "$D/four-screens.png" grid 250 250 1 $W 1 "HOST (red)=$F/host/h" "GUEST (green)=$F/guest/g" \
    "GUEST2 (blue)=$F/guest2/k" "GUEST3 (purple)=$F/guest3/m"
py "$T/layers.py" "$D" "$H/L" "$H/h" 790 $W                                   # layers-1..4.png
ph=$(mktemp -d)
for f in $(seq 740 900); do n=$(printf %04d $f)
  ln -s "$H/L$n-game.ppm" "$ph/G$n.ppm"; ln -s "$H/h$(printf %04d $((f + 1))).ppm" "$ph/F$n.ppm"; done
for L in wide tall; do
  py "$T/../../tools/makegif.py" "$D/sync-$L.gif" $L 1800 1865 1 $W 1 "HOST'S SCREEN=$H/h" "GUEST'S SCREEN=$G/g"
  py "$T/../../tools/makegif.py" "$D/tiles-$L.gif" $L 1595 1660 1 $W 1 "HOST'S SCREEN=$H/h" "GUEST'S SCREEN=$G/g"
  py "$T/../../tools/makegif.py" "$D/gg-$L.gif" $L 1935 2002 1 $W 1 "HOST'S SCREEN=$H/h" "GUEST'S SCREEN=$G/g"
  py "$T/../../tools/makegif.py" "$D/phantom-$L.gif" $L 760 825 1 $W 1 "THE GAME'S OWN FRAME=$ph/G" "WITH THE OTHER PILOT=$ph/F"
done
rm -rf "$ph"
py "$T/../../tools/makegif.py" "$D/flames.gif" wide 770 817 1 0,0,1,1 4 "OUR SHIP (the game's)=$H/h@94,56,146,112" \
    "THE OTHER PILOT'S=$H/h@176,88,228,144"
echo "figures in $D (the share image img-share.jpg and the related posts' thumbnails are made by hand)"
