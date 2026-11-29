#!/bin/bash
# The native lobby client (wclobby_hall_*) and the browser page in one lobby
# (ctest/hall-page.mjs).  GAME_FILE is Wing Commander's GOG installer for the
# page; PLAYWRIGHT_DIR a directory with playwright in it.
#
#   ./hall.sh         a local lobby server and the tree's web/dist (scripts/build-web.sh)
#   ./hall.sh live    the public server and the live page, in a lobby of its own
set -e
here="$(cd "$(dirname "$0")" && pwd)"
crate="$here/.."
root="$crate/.."
lobbylink="$crate/../lobbylink"
OUT="${OUT:-/tmp/wclobby-hall}"
mkdir -p "$OUT"

(cd "$crate" && cargo build --release)
gcc -g -O1 -Wall -o "$here/hall_test" "$here/hall_test.c" -I"$crate/include" \
    "$crate/target/release/libwclobby.a" -lgcc_s -lutil -lrt -lpthread -lm -ldl

hall="WC1RE-HALLTEST-$(tr -dc A-Z0-9 < /dev/urandom | head -c 6)"
if [ "${1:-}" = live ]; then
    exec node "$here/hall-page.mjs" https://fireflyk64.github.io/dosbox/ "" "$hall" - 2> "$OUT/native.log"
fi

(cd "$lobbylink" && CGO_ENABLED=0 go build -o dist/p2p-lobby-server ./cmd/p2p-lobby-server)
printf '[rooms]\nmax_players_hard = 256\n' > "$OUT/lobby.toml"
"$lobbylink/dist/p2p-lobby-server" --config "$OUT/lobby.toml" --listen-http 127.0.0.1:8797 \
    --allowed-origin http://localhost:8766 --public-url http://127.0.0.1:8797 --allow-no-origin > "$OUT/lobby.log" 2>&1 &
server=$!
python3 "$root/web/serve.py" 8766 > "$OUT/http.log" 2>&1 &
http=$!
trap 'kill $server $http 2>/dev/null' EXIT
sleep 1
node "$here/hall-page.mjs" http://localhost:8766/ http://127.0.0.1:8797 "$hall" "" 2> "$OUT/native.log"
