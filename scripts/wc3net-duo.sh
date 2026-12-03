#!/bin/bash
# Two Wing Commander III machines over TCP (natively): the host and a guest, each with its own copy of the hard-disk
# files (saves, WC3.CFG), the same DATA.DAT.  docs/wc3.md.
#
#   scripts/wc3net-duo.sh [seconds] [host key script] [guest key script]
#
#   OUT=        where the logs and pictures go (default /tmp/wc3duo: host/ and guest/)
#   PORT=       the host's TCP port (default 7451)
#   ROUTE=launch   the host flies the route to a flight (the intro skipped, Flight Control, the briefing skipped,
#               Hobbes chosen, the flight deck, launched); the guest skips the intro and is led by the host
#   HOSTENV= / GUESTENV=   more of each machine's environment
#   GUEST_DELAY=  seconds between the host's start and the guest's (default 3)
#   GUESTS=2    a second guest too (out guest2/, callsign GUEST2, its key script GUEST2KEYS=, more environment
#               GUEST2ENV=): a room of three (WCPLAYERS=3 on the host)
#   WC3DIR=, DOSBOX=, CYCLES= as scripts/wc3run.sh
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT=${OUT:-/tmp/wc3duo}; mkdir -p $OUT/host $OUT/guest
GUESTS=${GUESTS:-1}
[ "$GUESTS" -ge 2 ] && mkdir -p $OUT/guest2
DUR=${1:-200}; HOSTKEYS=${2:-}; GUESTKEYS=${3:-}
PORT=${PORT:-7451}
if (echo > /dev/tcp/127.0.0.1/$PORT) 2>/dev/null; then echo "port $PORT is taken: PORT=<another>"; exit 2; fi
route_host=""; route_guest=""
if [ "${ROUTE:-launch}" = launch ]; then
  route_host="6:esc,10:esc,15:!mouse=0.5:0.9,16:!button=0:1,16.2:!button=0:0,27:!mouse=0.12:0.45,27.5:!button=0:1,27.7:!button=0:0,32:esc,34:esc,37:!mouse=0.12:0.46,37.5:!button=0:1,37.7:!button=0:0,52:!mouse=0.96:0.5,52.5:!button=0:1,52.7:!button=0:0,92:a"
  route_guest="6:esc,10:esc"
fi
join() { local a="$1" b="$2"; if [ -n "$a" ] && [ -n "$b" ]; then echo "$a,$b"; else echo "$a$b"; fi; }
OUT=$OUT/host COPY=1 SHOW=0 ENV="WCPORT=$PORT WCCALLSIGN=HOST WCPLAYERS=$((GUESTS + 1)) ${HOSTENV:-}" $ROOT/scripts/wc3run.sh $DUR "$(join "$route_host" "$HOSTKEYS")" &
H=$!
sleep ${GUEST_DELAY:-3}
OUT=$OUT/guest COPY=1 SHOW=0 ENV="WCHOST=127.0.0.1 WCPORT=$PORT WCCALLSIGN=GUEST ${GUESTENV:-}" $ROOT/scripts/wc3run.sh $DUR "$(join "$route_guest" "$GUESTKEYS")" &
G=$!
G2=
if [ "$GUESTS" -ge 2 ]; then
  sleep ${GUEST_DELAY:-3}
  OUT=$OUT/guest2 COPY=1 SHOW=0 ENV="WCHOST=127.0.0.1 WCPORT=$PORT WCCALLSIGN=GUEST2 ${GUEST2ENV:-}" $ROOT/scripts/wc3run.sh $DUR "$(join "$route_guest" "${GUEST2KEYS:-}")" &
  G2=$!
fi
wait $H $G $G2
for m in host guest $([ "$GUESTS" -ge 2 ] && echo guest2); do echo "== $m"; grep -a 'WC3:\|wc3: room\|wc3: to Flight\|quit' $OUT/$m/run.err | cut -c8-200 | tail -${SHOW:-25}; done
