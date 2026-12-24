#!/bin/bash
# Privateer 2: the rigs' test pilot (!p2bot, src/cpu/wcnet_p2.cpp) against the game's pilots, the new brains and the
# game's own (WCP2RAM=classic), N fights each; a line a fight in $OUT/fights.txt.  docs/privateer2.md, 5a.
#
#   scripts/priv2-botfights.sh [fights each (3)] [seconds a fight (150)] [the pirates' type (108)] [our ship's row (-1: the save's)]
#
#   COUNT= the pirates at a time, 1 or 2 (default 2)
#   BOT=   the pilot's skill (1 the careful one, 0.5 a middling one; default 1)
#   OUT=   where (default /tmp/p2bot)    SAVE=  the saved game (default ../p2saves/GUN.IFF)
#   MODES= "new classic" (default) or one of them
N=${1:-3}; SECS=${2:-150}; TYPE=${3:-108}; ROW=${4:--1}
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT=${OUT:-/tmp/p2bot}; mkdir -p $OUT
SAVE=${SAVE:-$ROOT/../p2saves/GUN.IFF}
mv_() { echo "$1:!mouse=$(awk "BEGIN{print $2/640}"):$(awk "BEGIN{print $3/480}")"; }
ck() { echo "$(mv_ $(awk "BEGIN{print $1-0.3}") $(($2+12)) $(($3+12))),$(mv_ $1 $2 $3),$(awk "BEGIN{print $1+0.8}"):!button=0:1,$(awk "BEGIN{print $1+1.1}"):!button=0:0"; }
# (the load screen's first slot, LOAD, the customs hall's way out: in space by ~36 s)
SPACE="$(ck 14 340 202),$(ck 16 451 445),$(ck 26 40 240)"
SHIP=""; [ "$ROW" -ge 0 ] 2>/dev/null && SHIP=",23:!p2w=121f40:$(printf %x $ROW)"
for mode in ${MODES:-new classic}; do
  for n in $(seq 1 $N); do
    env=""; [ $mode = classic ] && env="WCP2RAM=classic"
    ( cd $ROOT && OUT=$OUT/run COPY=1 SAVE=$SAVE ENV="WCP2MOVIES=0 WCP2COCKPIT=0 $env" \
        scripts/priv2run.sh $((SECS * 4 + 240)) "$SPACE$SHIP,41:!p2god=1,45:!p2bot=$SECS:$TYPE:${BOT:-1}:${COUNT:-2}" > /dev/null 2>&1 )
    line=$(grep -a "P2 bot" $OUT/run/run.err | tail -1 | sed 's/^wcnet: //')
    echo "$mode $n row $ROW: ${line:-NO RESULT}" | tee -a $OUT/fights.txt
  done
done
