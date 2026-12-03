#!/bin/bash
# Wing Commander III headless, one machine: GOG's layout (C: = the hard-disk files, D: = DATA.DAT, the four CDs in
# one ISO image), WC3.EXE run from D: as GOG's launcher does, then the key script; the log and the pictures land in
# $OUT (default /tmp/wc3run).  docs/wc3.md.
#
#   scripts/wc3run.sh [seconds] [key script]
#
#   WC3DIR=     the game: c/ (WC3/WC3.CFG, WC3/WC3.CON, OBJECTS.TRE as GOG installs them) and DATA.DAT
#               (default ../wc3game beside this tree)
#   DOSBOX=     the emulator (default build-native/src/dosbox)
#   CYCLES=     the emulated CPU (default 60000; GOG's own conf says 150000)
#   ENV=        more of the environment ("WCPORT=7400", "WCLAB=/tmp/lab")
#   COPY=1      the hard-disk files copied into $OUT/c first (each machine its own saves and WC3.CFG)
#   ARGS=       the program's arguments
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT=${OUT:-/tmp/wc3run}; mkdir -p $OUT; rm -f $OUT/*.ppm $OUT/*.txt
DUR=${1:-90}; SCRIPT=${2:-}
WC3DIR=${WC3DIR:-$ROOT/../wc3game}
DOSBOX=${DOSBOX:-$ROOT/build-native/src/dosbox}
[ -f "$WC3DIR/DATA.DAT" ] || { echo "no Wing Commander III at $WC3DIR (DATA.DAT + c/ from GOG's installer, see docs/wc3.md)"; exit 2; }
CDIR=$WC3DIR/c
if [ -n "${COPY:-}" ]; then
  rm -rf $OUT/c; mkdir -p $OUT/c; cp -a "$WC3DIR"/c/. $OUT/c/; CDIR=$OUT/c
fi
cat > $OUT/wc3.conf <<CONF
[sdl]
output=surface
[dosbox]
machine=svga_s3
memsize=32
[cpu]
core=normal
cycles=fixed ${CYCLES:-60000}
[sblaster]
sbtype=sb16
irq=5
dma=1
hdma=5
[autoexec]
@echo off
mount c $CDIR
imgmount d $WC3DIR/DATA.DAT -t iso
d:
wc3 ${ARGS:-}
CONF
( cd $OUT && env ${ENV:-} SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy WCNET_LOG=${WCNET_LOG:-2} WCNET_KEYSCRIPT_FROM=boot \
    WCNET_DUMP_DIR=$OUT WCNET_KEYSCRIPT="$SCRIPT" timeout -s KILL $DUR $DOSBOX -conf $OUT/wc3.conf > $OUT/run.out 2> $OUT/run.err )
tail -${SHOW:-5} $OUT/run.err
