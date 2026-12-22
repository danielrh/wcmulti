#!/bin/bash
# Wing Commander Academy flown by two native instances over TCP, headless (docs/academy.md).
#
#   scripts/wcanet-duo.sh OUT [seconds] [gauntlet|mission|wingman|turret]
#
#   gauntlet  both click GAUNTLET; the host clears each wave (!killfoes): the waves follow each other on both
#   mission   the host builds a mission of two nav points and clicks EXECUTE; the guest clicks GAUNTLET and must follow
#             the host into the mission; the host clears each nav point and takes the autopilot
#   wingman   the host picks Hobbes, places a ship and clicks EXECUTE; the guest flies Hobbes's ship
#   turret    the host picks a Broadsword and LightSpeed and clicks GAUNTLET; the guest is the Broadsword's gunner
#
# WCA_DIR is the installed game (default ./wca: WCA.EXE and GAMEDAT, without GOG's GAMEDAT/WCATMP -- the game then makes
# its own console state and nav point files).  DOSBOX is the emulator (default build-native/src/dosbox).  Each instance
# gets a copy of the game in OUT/h and OUT/c, its log in err.txt and its screenshots as .ppm.  Ends with "WCA DUO OK"
# when the logs show what the scenario asks.
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT=${1:?an output directory}; DUR=${2:-120}; WHAT=${3:-gauntlet}
GAME=${WCA_DIR:-$ROOT/wca}
DOSBOX=${DOSBOX:-$ROOT/build-native/src/dosbox}
PORT=${WCPORT:-$((14000 + RANDOM % 2000))}
[ -f "$GAME/WCA.EXE" ] || { echo "no WCA.EXE in $GAME (WCA_DIR)"; exit 2; }
mkdir -p "$OUT/h" "$OUT/c"; rm -rf "$OUT/h/"* "$OUT/c/"*
for d in h c; do cp -rL "$GAME" "$OUT/$d/game"; rm -f "$OUT/$d/game/GAMEDAT/WCATMP" "$OUT/$d/game"/GAMEDAT/AS.[0-3]; done
printf '[cpu]\ncycles=fixed 12000\n' > "$OUT/fast.conf"
cl() { awk -v t="$1" -v x="$2" -v y="$3" 'BEGIN { printf "%s:!mouse=%s:%s,%.1f:!button=0:1,%.1f:!button=0:0", t, x, y, t + 0.7, t + 1.0 }'; }
ROOMS="8:esc,$(cl 12 0.5 0.65)"                 # past the opening, into the console
case "$WHAT" in
gauntlet)
    HK="$ROOMS,$(cl 18 0.15 0.22),35:!killfoes,44:!shot=h-wave1,70:!killfoes,95:!killfoes"
    CK="$ROOMS,$(cl 22 0.15 0.22),44:!shot=c-wave1" ;;
mission)
    HK="$ROOMS,$(cl 16 0.367 0.667),$(cl 18 0.54 0.2),$(cl 20 0.6 0.25),$(cl 22 0.24 0.36),$(cl 24 0.367 0.667),$(cl 26 0.5 0.22),$(cl 28 0.895 0.925)"
    HK="$HK,48:!tail=foe:300,50:!shot=h-nav1,52:!killfoes,62:a,84:!tail=foe:300,86:!shot=h-nav2,88:!killfoes,94:a"
    CK="$ROOMS,$(cl 36 0.15 0.22),48:!tail=npc:300,50:!shot=c-nav1,86:!shot=c-nav2" ;;
wingman)
    HK="$ROOMS,$(cl 16 0.367 0.667),$(cl 18 0.54 0.2),$(cl 20 0.895 0.33),$(cl 23 0.41 0.285),$(cl 26 0.44 0.485),$(cl 30 0.895 0.925),54:!shot=h-flight,70:!killfoes,80:a"
    CK="$ROOMS,$(cl 40 0.895 0.925),54:!shot=c-flight" ;;
turret)
    HK="$ROOMS,$(cl 16 0.895 0.215),$(cl 19 0.46 0.195),$(cl 22 0.675 0.465),$(cl 25 0.895 0.33),$(cl 28 0.41 0.405),$(cl 31 0.44 0.485),$(cl 35 0.15 0.22),58:!shot=h-flight,75:!killfoes"
    CK="$ROOMS,$(cl 42 0.895 0.925),52:+space,58:!shot=c-turret,62:-space" ;;
*) echo "gauntlet, mission, wingman or turret"; exit 2 ;;
esac
run() { # dir keys env...
    local d=$1 k=$2; shift 2
    ( cd "$d" && env "$@" WCPORT="$PORT" WCNET_LOG="${WCNET_LOG:-2}" WCNET_DUMP_DIR="$d" WCNET_KEYSCRIPT_FROM=boot WCNET_KEYSCRIPT="$k" \
        SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy timeout -s KILL "$DUR" "$DOSBOX" -conf "$OUT/fast.conf" \
        -c "mount c $d/game" -c "c:" -c "wca" -c exit > "$d/out.txt" 2> "$d/err.txt" )
}
run "$OUT/h" "$HK" WCHOST= WCCALLSIGN=HOSTCHEAT &
sleep 2
run "$OUT/c" "$CK" WCHOST=127.0.0.1 WCCALLSIGN=WINGCHEAT &
wait
ok=1
want() { grep -q -- "$2" "$OUT/$1/err.txt" && echo "ok   $1: $2" || { echo "FAIL $1: $2"; ok=0; }; }
want c "Academy: flying by the host's records"
want h "sending mission start state"
case "$WHAT" in
gauntlet)
    want h "mission ended: cleared the wave"; want c "server ended the mission: cleared the wave"
    want h "Academy: the Gauntlet, level 1 wave 2"; want c "the Gauntlet, level 1 wave 2" ;;
mission)
    want c "our console's choice (the Gauntlet) follows it"; want c "a built mission, nav point 2 of 2"
    want c "replay autopilot camera"; want h "reported damage to\|mission ended: landed" ;;
wingman)
    want h "a wingman of the mission"; want c "server ended the mission: landed" ;;
turret)
    want h "LightSpeed chosen in a ship with turrets"; want h "(the gunner,"; want c "(the gunner)"
    want h "the gunner fires a turret"; want c "the Gauntlet, level 1 wave 2"
    grep -q "spawn mission ship 10" "$OUT/h/err.txt" && { echo "FAIL h: LightSpeed's ship was spawned"; ok=0; } ;;
esac
grep -q "Sorry, an error\|Trampoline re-entered" "$OUT"/h/err.txt "$OUT"/c/err.txt && { echo "FAIL an error in a log"; ok=0; }
[ $ok = 1 ] && echo "WCA DUO OK" || { echo "WCA DUO FAILED"; exit 1; }
