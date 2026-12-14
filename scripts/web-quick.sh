#!/bin/bash
# The site's one-game pages (docs/quickplay.md) in two browser pages against a local lobby server
# (scripts/web-quick.mjs): the build as deployed (web/dist, its quick/<name>/ pages beside it), Play pressed in each.
# Ends "QUICK PAGE OK".
#
#   scripts/web-quick.sh [seconds]
#   GAME=rap (default) | tv | rv: the page (/quick/raptor, /quick/tv, /quick/vega); RACE=1 both press Play at once;
#   HARD=1 (TV) the first page asks for Hard; PHONE=1 the second page a phone's; DROPIN=1, SHOTDOWN=one|all, DOSBOX=1 (scripts/web-quick.mjs); PORT, LOBBY_PORT
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT=${OUT:-/tmp/web-quick}; mkdir -p $OUT; rm -f $OUT/*.png
DUR=${1:-60}
PORT=${PORT:-8873}; LOBBY_PORT=${LOBBY_PORT:-8874}
GAME=${GAME:-rap}
case $GAME in rap) DIR=raptor;; tv) DIR=tv;; rv) DIR=vega;; *) echo "GAME: rap, tv or rv"; exit 2;; esac
PW="${PLAYWRIGHT_DIR:-$HOME/dev/beauty}"
LOBBY_BIN=${LOBBY_BIN:-$ROOT/build-web/p2p-lobby-server}
[ -x "$LOBBY_BIN" ] || LOBBY_BIN=$HOME/dev/priv/build-web/p2p-lobby-server
printf '[rooms]\nmax_players_hard = 8\n' > $OUT/lobby.toml
"$LOBBY_BIN" --config $OUT/lobby.toml --listen-http 127.0.0.1:$LOBBY_PORT --allowed-origin "http://localhost:$PORT,http://127.0.0.1:$PORT" \
    --public-url http://127.0.0.1:$LOBBY_PORT --allow-no-origin > $OUT/lobby.log 2>&1 &
LPID=$!
export WEB_ROOT="$OUT/dist"
rm -rf "$WEB_ROOT" && mkdir -p "$WEB_ROOT"
for f in "$ROOT"/web/dist/*; do [ "$(basename "$f")" = wc.tar.gz ] || ln -s "$f" "$WEB_ROOT/"; done
python3 "$ROOT/web/serve.py" $PORT > $OUT/http.log 2>&1 &
HPID=$!
trap 'kill $LPID $HPID 2>/dev/null' EXIT
sleep 1
# (MJS=web-tv-split.mjs: Terminal Velocity's split screen, one page)
PLAYWRIGHT_DIR="$PW" SHOT_DIR=$OUT GAME=$GAME timeout -s KILL $((DUR + 400)) node "$ROOT/scripts/${MJS:-web-quick.mjs}" \
    "http://localhost:$PORT/quick/$DIR/" "http://127.0.0.1:$LOBBY_PORT" $DUR 2>&1 | tee $OUT/run.log
