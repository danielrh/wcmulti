#!/bin/bash
# Privateer 2, two (or more) machines over TCP on this one, each its own copy of the game: every one loads the saved
# game in its first slot (SAVE=, one with a ship, at a customs hall) and lifts off, so they meet at the planet's nav
# point; each with its own extra key script.  The logs in $OUT/host and $OUT/guest (run.err), pictures there too.
# docs/privateer2.md.
#
#   scripts/priv2net-duo.sh [seconds] [the host's extra key script] [the guest's]
#
#   SAVE=        the saved game (default ../p2saves/GUN.IFF beside this tree: a Straith with two Stream Lasers at Hermes)
#   HSAVE= GSAVE=  the host's and the guests' own saved games (default SAVE)
#   PORT=        the TCP port (default 7491)
#   PLAYERS=3..8 more guests (guest2..: $OUT/guest2 ...), a room of that many seats; G2X= ... their extra key scripts
#   GUEST_LATE=  seconds the guest starts after the host (default 2)
#   ROUTE=none   no route: the extra key scripts are all
#   HOSTENV= GUESTENV=   more of each one's environment
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT=${OUT:-/tmp/p2duo}; mkdir -p $OUT/host $OUT/guest
DUR=${1:-120}; HX=${2:-}; GX=${3:-}
PORT=${PORT:-7491}
SAVE=${SAVE:-$ROOT/../p2saves/GUN.IFF}
BIN=$OUT/dosbox
cp -f ${DOSBOX:-$ROOT/build-native/src/dosbox} $BIN
# a left click at a spot of the 640 x 480 screen at a time: the pointer brought there from beside it (a hot spot wakes
# on the pointer's move), the button down and up
click() { awk -v t=$1 -v x=$2 -v y=$3 'BEGIN{printf "%.1f:!mouse=%.4f:%.4f,%.1f:!mouse=%.4f:%.4f,%.1f:!button=0:1,%.1f:!button=0:0", t-0.3,(x+12)/640,(y+12)/480, t,x/640,y/480, t+0.8, t+1.1}'; }
# the load screen's first slot, its LOAD; the customs hall's way out to the pad (the left door): in space by ~36 s
route="$(click 14 340 202),$(click 16 451 445),$(click 26 40 240)"
[ "${ROUTE:-}" = none ] && route=""
PLAYERS=${PLAYERS:-2}
COPY=1 SAVE="${HSAVE:-$SAVE}" OUT=$OUT/host DOSBOX=$BIN ENV="WCP2MOVIES=0 WCPORT=$PORT WCPLAYERS=$PLAYERS WCCALLSIGN=HOST ${HOSTENV:-}" SHOW=0 \
    $ROOT/scripts/priv2run.sh $DUR "$route${HX:+${route:+,}$HX}" &
PIDS=$!
sleep ${GUEST_LATE:-2}
COPY=1 SAVE="${GSAVE:-$SAVE}" OUT=$OUT/guest DOSBOX=$BIN ENV="WCP2MOVIES=0 WCHOST=127.0.0.1 WCPORT=$PORT WCCALLSIGN=GUEST ${GUESTENV:-}" SHOW=0 \
    $ROOT/scripts/priv2run.sh $DUR "$route${GX:+${route:+,}$GX}" &
PIDS="$PIDS $!"
who="host guest"
for n in 2 3 4 5 6 7; do
  [ $PLAYERS -gt $n ] || continue
  mkdir -p $OUT/guest$n; x=G${n}X
  COPY=1 SAVE="${GSAVE:-$SAVE}" OUT=$OUT/guest$n DOSBOX=$BIN ENV="WCP2MOVIES=0 WCHOST=127.0.0.1 WCPORT=$PORT WCCALLSIGN=GUEST$n ${GUESTENV:-}" SHOW=0 \
      $ROOT/scripts/priv2run.sh $DUR "$route${!x:+${route:+,}${!x}}" &
  PIDS="$PIDS $!"; who="$who guest$n"
done
wait $PIDS
for w in $who; do
  echo "== $w"
  grep -a "Privateer 2" $OUT/$w/run.err | grep -v "film '" | cut -c1-200 | tail -${SHOWN:-12}
done
