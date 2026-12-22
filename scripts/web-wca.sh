#!/bin/bash
# Wing Commander Academy in the browser build, end to end, in two headless Chrome pages against a local lobby server
# (scripts/web-wca.mjs; docs/academy.md).  Needs web/dist from scripts/build-web.sh and the game: GOG's installer
# (setup_wing_commander_academy_....exe) or a .zip of its folder.
#
#   GAME_FILE=/path/to/setup_wing_commander_academy.exe scripts/web-wca.sh [mission|gauntlet|turret|trio]
#
# Logs and screenshots land in $OUT (default /tmp/web-wca).
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${OUT:-/tmp/web-wca}"
PORT="${PORT:-8775}"
LOBBY_PORT="${LOBBY_PORT:-8795}"
[ -n "${GAME_FILE:-}" ] || { echo "GAME_FILE (GOG's Wing Commander Academy installer, or a .zip of its folder) is required"; exit 2; }
mkdir -p "$OUT"
export PATH="$PATH:/usr/local/go/bin"
LOBBY="$ROOT/build-web/p2p-lobby-server"
if [ ! -x "$LOBBY" ]; then
    echo "building the lobby server"
    (cd "$ROOT/lobbylink" && CGO_ENABLED=0 go build -trimpath -o "$LOBBY" ./cmd/p2p-lobby-server) || exit 1
fi
PW="${PLAYWRIGHT_DIR:-$ROOT/build-web/playwright}"
if [ ! -d "$PW/node_modules/playwright" ]; then
    echo "installing playwright into $PW"
    mkdir -p "$PW" && (cd "$PW" && npm init -y >/dev/null && npm i --silent playwright) || exit 1
fi
"$LOBBY" --listen-http "127.0.0.1:$LOBBY_PORT" --allowed-origin "http://localhost:$PORT,http://127.0.0.1:$PORT" \
    --public-url "http://127.0.0.1:$LOBBY_PORT" --allow-no-origin > "$OUT/lobby.log" 2>&1 &
LOBBY_PID=$!
python3 "$ROOT/web/serve.py" "$PORT" > "$OUT/http.log" 2>&1 &
HTTP_PID=$!
trap 'kill $LOBBY_PID $HTTP_PID 2>/dev/null' EXIT
sleep 1
PLAYWRIGHT_DIR="$PW" SHOT_DIR="$OUT" GAME_FILE="$GAME_FILE" node "$ROOT/scripts/web-wca.mjs" \
    "http://localhost:$PORT/" "http://127.0.0.1:$LOBBY_PORT" "$@" 2>&1 | tee "$OUT/run.log"
exit "${PIPESTATUS[0]}"
