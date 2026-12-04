#!/bin/bash
# Privateer's crew soaked in three browser pages, cycle after cycle (scripts/web-priv-crewsoak.mjs; PRIVTESTRIG.md):
# web/dist served on PORT, a local lobby on LOBBY_PORT, the findings in OUT.
#
#   scripts/web-priv-crewsoak.sh
#     SAVE=      the pilot's saved game (default privsaves/GALAXY01.SAV: a Galaxy with two turrets at Oxford)
#     PAD=       its ship on the base's pad, as x:y of the screen (default 0.60:0.72, Oxford's)
#     NAV=       the nav map's button picked before the autopilot (default 1: Oxford's Nav 1, the jump to Saxtogue)
#     JUMPS= MAXWAIT= TOUGH=   a cycle's jumps (6), the most seconds of a wait at a jump point (90), the pilot's armour
#                kept (1)
#     CYCLES= HOURS= STOP=     cycles (0: until HOURS, default 8); STOP=0 goes on after a finding
#     LAG= JITTER= DROP=       the link made worse, each cycle at random within a range ("50-250": ms; DROP in %)
#     THROTTLE=  the pages' CPU slowed ("3" the gunners', "3:pilot", "3:all")
#     PAGE_ENV=  more of the emulator's environment ("K=V,K=V")
#     PORT= LOBBY_PORT= OUT=   (8895, 8896, /tmp/web-priv-crewsoak)
#     PAGE_URL=  another page instead of this tree's web/dist (https://fireflyk64.github.io/dosbox/: the site as players
#                have it; the local lobby lets its origin in)
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
export OUT=${OUT:-/tmp/web-priv-crewsoak}; mkdir -p "$OUT"
# (who to stop: this script's session -- the lobby, the page's server, node and Chrome are all in it --
# scripts/web-priv-crewsoak-stop.sh)
ps -o sid= -p $$ | tr -d ' ' > "$OUT/soak.sid"
PORT=${PORT:-8895}; LOBBY_PORT=${LOBBY_PORT:-8896}
for p in $PORT $LOBBY_PORT; do
  (echo > /dev/tcp/127.0.0.1/$p) 2>/dev/null && { echo "port $p is taken: PORT= / LOBBY_PORT= others"; exit 2; }
done
export SAVE=${SAVE:-$ROOT/privsaves/GALAXY01.SAV}
[ -f "$SAVE" ] || { echo "no save at $SAVE"; exit 2; }
GAME_FILE=${GAME_FILE:-$(ls "$ROOT"/setup_wing_commander_privateer*.exe /home/sandbox/dev/dosbox3d/setup_wing_commander_privateer*.exe 2>/dev/null | head -1)}
[ -f "$GAME_FILE" ] || { echo "no Privateer installer (GAME_FILE=)"; exit 2; }
PW="${PLAYWRIGHT_DIR:-/home/sandbox/dev/beauty}"
LOBBYSERVER=${LOBBYSERVER:-$ROOT/build-web/p2p-lobby-server}
ORIGINS="http://localhost:$PORT,http://127.0.0.1:$PORT"
[ -n "${PAGE_URL:-}" ] && ORIGINS="$ORIGINS,$(echo "$PAGE_URL" | sed -E 's#^(https?://[^/]+).*#\1#')"
printf '[rooms]\nmax_players_hard = 8\n' > "$OUT/lobby.toml"
"$LOBBYSERVER" --config "$OUT/lobby.toml" --listen-http 127.0.0.1:$LOBBY_PORT --allowed-origin "$ORIGINS" \
    --public-url http://127.0.0.1:$LOBBY_PORT --allow-no-origin > "$OUT/lobby.log" 2>&1 &
LPID=$!
HPID=
if [ -z "${PAGE_URL:-}" ]; then
  # (the site as deployed: no wc.tar.gz)
  export WEB_ROOT="$OUT/dist"
  mkdir -p "$WEB_ROOT"
  for f in "$ROOT"/web/dist/*; do [ "$(basename "$f")" = wc.tar.gz ] || ln -sfn "$f" "$WEB_ROOT/"; done
  python3 "$ROOT/web/serve.py" $PORT > "$OUT/http.log" 2>&1 &
  HPID=$!
  PAGE_URL="http://localhost:$PORT/"
fi
trap 'kill $LPID $HPID 2>/dev/null' EXIT
sleep 1
HRS=${HOURS:-8}
# (the report names the build: the tree's commit and the stamp in the wasm the page serves)
if [ -f "$ROOT/web/dist/dosbox.wasm" ] && [ "$PAGE_URL" = "http://localhost:$PORT/" ]; then
  export BUILD="tree $(git -C "$ROOT" rev-parse --short HEAD 2>/dev/null), wasm $(strings -n 8 "$ROOT/web/dist/dosbox.wasm" | grep -a 'built with' | grep -av SDL | head -1 | cut -d' ' -f1)"
fi
PLAYWRIGHT_DIR="$PW" timeout -s KILL $(awk "BEGIN { print int(($HRS * 60 + 45) * 60) }") node "$ROOT/scripts/web-priv-crewsoak.mjs" "$PAGE_URL" \
    "http://127.0.0.1:$LOBBY_PORT" "$GAME_FILE" 2>&1 | tee -a "$OUT/run.log"
exit "${PIPESTATUS[0]}"
