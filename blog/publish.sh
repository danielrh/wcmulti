#!/bin/bash
# Publish a post: its index.html, and any pictures beside it, into the Pages clone's <post>/; commit, push, wait for
# the Pages build.  ./publish.sh <post> [message]
set -e
cd "$(dirname "$0")"
POST=${1:?usage: publish.sh <post> [message]}; MSG=${2:-"$POST: the page (from dosbox3d $(git rev-parse --short HEAD))"}
PAGES=${PAGES:-$HOME/dev/fireflyk64.github.io}
[ -f "$POST/index.html" ] || { echo "no $POST/index.html"; exit 2; }
( cd "$PAGES" && timeout 90 git pull -q --ff-only )
mkdir -p "$PAGES/$POST"
cp "$POST/index.html" "$PAGES/$POST/"
for f in "$POST"/*.{png,gif,jpg,jpeg,webp,svg,mp4}; do [ -f "$f" ] && cp "$f" "$PAGES/$POST/"; done
cd "$PAGES"
git add "$POST"
git diff --cached --quiet && { echo "nothing changed"; exit 0; }
git commit -q -m "$MSG"
timeout 90 git push -q origin main
c=$(git rev-parse --short=7 HEAD)
for i in $(seq 1 40); do
  s=$(gh api repos/fireflyk64/fireflyk64.github.io/pages/builds --jq '.[0].status+" "+.[0].commit[0:7]' 2>/dev/null || true)
  case "$s" in "built $c"|"errored $c") break;; esac; sleep 15
done
echo "Pages: $s -- https://fireflyk64.github.io/$POST/"
