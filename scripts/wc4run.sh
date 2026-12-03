#!/bin/bash
# Wing Commander IV (GOG's DVD edition: a Windows 95 program) headless, one machine: C: = the game's folder as GOG
# installs it (wc4dvd.exe, the TRE files, vob\ with the movies), run by the Win32 layer (W32.COM, src/w32), then the
# key script; the log and the pictures land in $OUT (default /tmp/wc4run).  docs/wc4.md.
#
#   scripts/wc4run.sh [seconds] [key script]
#
#   WC4DIR=     the game's folder (default ../wc4game/c beside this tree)
#   DOSBOX=     the emulator (default build-native/src/dosbox)
#   CYCLES=     the emulated CPU (default max)
#   ENV=        more of the environment ("W32LOG=1", "WCPORT=7400")
#   COPY=1      the game's own files (not the movies) linked into $OUT/c first (each machine its own saves)
#   ARGS=       the program's arguments
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT=${OUT:-/tmp/wc4run}; mkdir -p $OUT; rm -f $OUT/*.ppm $OUT/*.txt
DUR=${1:-90}; SCRIPT=${2:-}
WC4DIR=${WC4DIR:-$ROOT/../wc4game/c}
DOSBOX=${DOSBOX:-$ROOT/build-native/src/dosbox}
[ -f "$WC4DIR/wc4dvd.exe" ] || { echo "no Wing Commander IV at $WC4DIR (GOG's installer unpacked, see docs/wc4.md)"; exit 2; }
CDIR=$WC4DIR
if [ -n "${COPY:-}" ]; then
  rm -rf $OUT/c; mkdir -p $OUT/c
  for f in "$WC4DIR"/*; do ln -s "$(readlink -f "$f")" "$OUT/c/$(basename "$f")"; done
  CDIR=$OUT/c
fi
cat > $OUT/wc4.conf <<CONF
[sdl]
output=surface
[dosbox]
machine=svga_s3
memsize=63
vmemsize=4
[cpu]
core=${CORE:-normal}
cycles=${CYCLES:-max}
[dos]
ems=false
[autoexec]
@echo off
mount c $CDIR
c:
w32 wc4dvd.exe ${ARGS:-}
CONF
( cd $OUT && env ${ENV:-} SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy WCNET_LOG=${WCNET_LOG:-1} WCNET_KEYSCRIPT_FROM=boot \
    WCNET_DUMP_DIR=$OUT WCNET_KEYSCRIPT="$SCRIPT" timeout -s KILL $DUR stdbuf -oL -eL $DOSBOX -conf $OUT/wc4.conf > $OUT/run.out 2> $OUT/run.err )
tail -${SHOW:-5} $OUT/run.err
