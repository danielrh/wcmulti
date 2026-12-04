#!/bin/bash
# Two Wing Commander IV machines over TCP (natively): the host and a guest, each with its own folder of links to the
# game's files (saves, WC4.CFG apart), run by the Win32 layer.  docs/wc4.md.
#
#   scripts/wc4net-duo.sh [seconds] [host key script] [guest key script]
#
#   OUT=        where the logs and pictures go (default /tmp/wc4duo: host/ and guest/)
#   PORT=       the host's TCP port (default 7461)
#   ROUTE=sim   both machines fly the route to the first flight (the simulator with Maniac: Esc through the movies,
#               Up and Enter at their choices, 1 to Maniac's first question); ROUTE=none: no route
#   HOSTENV= / GUESTENV=   more of each machine's environment
#   GUEST_DELAY=  seconds between the host's start and the guest's (default 3)
#   THIRD=1     a third machine too (its key script THIRDKEYS=, its environment THIRDENV=): a room of three
#   WC4DIR=, DOSBOX=, CYCLES= as scripts/wc4run.sh
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT=${OUT:-/tmp/wc4duo}; mkdir -p $OUT/host $OUT/guest
SEATS=2; [ -n "${THIRD:-}" ] && { SEATS=3; mkdir -p $OUT/third; }
DUR=${1:-150}; HOSTKEYS=${2:-}; GUESTKEYS=${3:-}
PORT=${PORT:-7461}
if (echo > /dev/tcp/127.0.0.1/$PORT) 2>/dev/null; then echo "port $PORT is taken: PORT=<another>"; exit 2; fi
route=""
if [ "${ROUTE:-sim}" = sim ]; then
  for t in $(seq 6 3 42); do route="$route$t:esc,$((t+1)):up,$((t+2)):enter,"; done
  route="${route}50:1"
fi
join() { local a="$1" b="$2"; if [ -n "$a" ] && [ -n "$b" ]; then echo "$a,$b"; else echo "$a$b"; fi; }
sorted() { echo "$1" | tr ',' '\n' | grep -v '^$' | sort -t: -k1,1g | paste -sd, -; }
OUT=$OUT/host COPY=1 SHOW=0 ENV="WCPORT=$PORT WCCALLSIGN=HOST WCPLAYERS=$SEATS ${HOSTENV:-}" $ROOT/scripts/wc4run.sh $DUR "$(sorted "$(join "$route" "$HOSTKEYS")")" &
H=$!
sleep ${GUEST_DELAY:-3}
OUT=$OUT/guest COPY=1 SHOW=0 ENV="WCHOST=127.0.0.1 WCPORT=$PORT WCCALLSIGN=GUEST ${GUESTENV:-}" $ROOT/scripts/wc4run.sh $DUR "$(sorted "$(join "$route" "$GUESTKEYS")")" &
G=$!
T=
if [ -n "${THIRD:-}" ]; then
  sleep 2
  OUT=$OUT/third COPY=1 SHOW=0 ENV="WCHOST=127.0.0.1 WCPORT=$PORT WCCALLSIGN=THIRD ${THIRDENV:-}" $ROOT/scripts/wc4run.sh $DUR "$(sorted "$(join "$route" "${THIRDKEYS:-}")")" &
  T=$!
fi
wait $H $G $T
for m in host guest ${THIRD:+third}; do echo "== $m"; grep -a 'WC3:\|wc3: \(.*found\|a flight\|pilot\|.*wingman\|launched\)\|quit' $OUT/$m/run.err | cut -c8-200 | tail -${SHOW:-25}; done
