#!/bin/bash
# Terminal Velocity's sound with 1 to 4 pilots: that many pages of /tv as built (web/dist) in one room of a local lobby
# server, fighting, the emulator's sound buffer watched (WCMIXERSTATS): for each pilot the silent blocks ("dropouts":
# the chatter one hears), the game's speed against the clock, its frames a second.  docs/terminalvelocity.md.
#   scripts/web-tv-sound.sh [pilots] [seconds] [more of the address, "env.WCNET_TV_FPS=60"] [the CPU this many times slower]
# Only on a quiet machine: each page wants a core of its own (another job's load reads as chatter).  OUT=, PORT=
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
N=${1:-3}; SEC=${2:-60}; PORT=${PORT:-9311}; LOBBY=$((PORT + 1)); OUT=${OUT:-/tmp/web-tv-sound}
rm -rf "$OUT/dist"; mkdir -p "$OUT/dist"
LOBBY_BIN=$ROOT/build-web/p2p-lobby-server; [ -x "$LOBBY_BIN" ] || LOBBY_BIN=$HOME/dev/priv/build-web/p2p-lobby-server
printf '[rooms]\nmax_players_hard = 8\n' > "$OUT/lobby.toml"
"$LOBBY_BIN" --config "$OUT/lobby.toml" --listen-http 127.0.0.1:$LOBBY --allowed-origin "http://localhost:$PORT,http://127.0.0.1:$PORT" \
    --public-url http://127.0.0.1:$LOBBY --allow-no-origin > "$OUT/lobby.log" 2>&1 & A=$!
for f in "$ROOT"/web/dist/*; do [ "$(basename "$f")" = wc.tar.gz ] || ln -s "$f" "$OUT/dist/"; done
WEB_ROOT="$OUT/dist" python3 "$ROOT/web/serve.py" $PORT > "$OUT/http.log" 2>&1 & B=$!
trap 'kill $A $B 2>/dev/null' EXIT
sleep 1
OUT="$OUT/pilot" PLAYWRIGHT_DIR="${PLAYWRIGHT_DIR:-$HOME/dev/beauty}" timeout -s KILL $((SEC + 150)) node "$ROOT/scripts/web-tv-sound.mjs" \
    "http://localhost:$PORT/quick/tv/" "http://127.0.0.1:$LOBBY" "$N" "$SEC" "${3:-}" "${4:-1}"
