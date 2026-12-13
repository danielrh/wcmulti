#!/bin/bash
# A copy of the built page for a site with optional games turned on (docs/optional-games.md), without editing
# web/site.js: the page's files as built (or as another site serves them), a site.js of its own, the games' shareware.
#
#   scripts/site-variant.sh FROM OUT "doom wolf" [DEFAULT_GAME] [LOBBY] [TITLE]
#
#   FROM   a built page: web/dist, or a site's folder of it
#   OUT    the folder made (emptied first of the page's files; other files in it are left)
#   the games' archives are taken from web/demos (scripts/fetch-shareware.sh fetches and checks them)
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
FROM=${1:?FROM}; OUT=${2:?OUT}; GAMES=${3:?the games, as "doom wolf"}; DEFAULT=${4:-}; LOBBY=${5:-}; TITLE=${6:-}
declare -A ZIP=([doom]=doom19s.zip [wolf]=1wolf14.zip)
[ -f "$FROM/dosbox.wasm" ] && [ -f "$FROM/wc.js" ] || { echo "$FROM is not a built page" >&2; exit 2; }
grep -q 'TITLE } from "./site.js"' "$FROM/wc.js" || { echo "$FROM/wc.js is older than the site settings (TITLE)" >&2; exit 2; }
mkdir -p "$OUT/demos"
# every file of the page but the game packaged for local tests, and the one-game pages (another site's)
(cd "$FROM" && find . -type f ! -name wc.tar.gz ! -path './quick/*' ! -path './site/*' -print0) | while IFS= read -r -d '' f; do
    mkdir -p "$OUT/$(dirname "$f")" && cp -f "$FROM/$f" "$OUT/$f"
done
# (the visitor counter is fireflyk64.github.io's, its script at that site's top -- scripts/goatcounter.py: not this site's)
sed -i '/<script data-goatcounter=/d' "$OUT/index.html"
list=""
for g in $GAMES; do
    [ -n "${ZIP[$g]:-}" ] || { echo "unknown game: $g" >&2; exit 2; }
    "$ROOT/scripts/fetch-shareware.sh" "$g" >&2
    cp -f "$ROOT/web/demos/${ZIP[$g]}" "$OUT/demos/"
    list="$list${list:+, }\"$g\""
done
cat > "$OUT/site.js" <<JS
// This site's settings (the page's web/site.js; docs/optional-games.md in the page's source).
export const EXTRA_GAMES = [$list];
export const DEFAULT_GAME = "$DEFAULT";
export const LOBBY = "$LOBBY";
export const TITLE = "$TITLE";
JS
echo "$OUT: $(cat "$OUT/site.js" | grep -c export) settings, $(ls "$OUT/demos" | tr '\n' ' ')"
