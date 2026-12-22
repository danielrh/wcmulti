#!/bin/bash
# Privateer 2: The Darkening headless, one machine: GOG's layout (one folder, DARK.EXE under DOS4GW, the movies in
# MOVIES\), then the key script; the log and the pictures land in $OUT (default /tmp/priv2run).  docs/privateer2.md.
#
#   scripts/priv2run.sh [seconds] [key script]
#
#   P2DIR=      the game as GOG installs it (default ../p2game beside this tree)
#   DOSBOX=     the emulator (default build-native/src/dosbox)
#   CYCLES=     the emulated CPU (default 35000, GOG's own)
#   ENV=        more of the environment ("WCPORT=7400", "WCLAB=/tmp/lab")
#   COPY=1      the game's small files copied into $OUT/c first (each machine its own saves and DARK.CFG); the big
#               ones and MOVIES\ are linked
#   SAVE=       (with COPY=1) a saved game put in the first slot (GAME00.IFF)
#   NOMOVIES=1  (with COPY=1) no MOVIES\ folder
#   ARGS=       the program's arguments
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT=${OUT:-/tmp/priv2run}; mkdir -p $OUT; rm -f $OUT/*.ppm $OUT/*.txt
DUR=${1:-90}; SCRIPT=${2:-}
P2DIR=${P2DIR:-$ROOT/../p2game}
DOSBOX=${DOSBOX:-$ROOT/build-native/src/dosbox}
[ -f "$P2DIR/DARK.EXE" ] || { echo "no Privateer 2 at $P2DIR (GOG's installer unpacked, see docs/privateer2.md)"; exit 2; }
CDIR=$P2DIR
if [ -n "${COPY:-}" ]; then
  rm -rf $OUT/c; mkdir -p $OUT/c
  for f in "$P2DIR"/*; do
    b=$(basename "$f")
    [ -n "${NOMOVIES:-}" ] && [ "$b" = MOVIES ] && continue
    case "$b" in DOSBOX|__support|__redist|app|commonappdata|tmp|manual.pdf|goggame*) continue;; esac
    if [ -d "$f" ] || [ $(stat -Lc %s "$f") -gt 1000000 ]; then ln -s "$(readlink -f "$f")" "$OUT/c/$b"; else cp "$f" "$OUT/c/$b"; fi
  done
  # (GOG keeps the ten save slots apart, in __support/save, and lays them over C: as "cloud_saves")
  [ -f "$OUT/c/GAME00.IFF" ] || cp "$P2DIR"/__support/save/GAME*.IFF $OUT/c/ 2>/dev/null
  [ -n "${SAVE:-}" ] && cp "$SAVE" $OUT/c/GAME00.IFF
  CDIR=$OUT/c
fi
cat > $OUT/priv2.conf <<CONF
[sdl]
output=surface
[dosbox]
machine=svga_s3
memsize=16
[cpu]
core=normal
cycles=fixed ${CYCLES:-35000}
[sblaster]
sbtype=sb16
irq=7
dma=1
hdma=5
[autoexec]
@echo off
mount c $CDIR
c:
dark ${ARGS:-} ${REDIR:-}
CONF
( cd $OUT && env ${ENV:-} SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy WCNET_LOG=${WCNET_LOG:-2} WCNET_KEYSCRIPT_FROM=boot \
    WCNET_DUMP_DIR=$OUT WCNET_KEYSCRIPT="$SCRIPT" timeout -s KILL $DUR $DOSBOX -conf $OUT/priv2.conf > $OUT/run.out 2> $OUT/run.err )
tail -${SHOW:-5} $OUT/run.err
