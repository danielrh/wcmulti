#!/bin/bash
# A soak of scripts/web-priv-crewsoak.sh stopped: its node told first (its REPORT.md then says "stopped"), then the
# rest of its session (the lobby, the page's server, Chrome) and the launcher's reaper.
#   scripts/web-priv-crewsoak-stop.sh <the soak's folder>
OUT=${1:?usage: web-priv-crewsoak-stop.sh SOAK_FOLDER}
[ -f "$OUT/node.pid" ] && kill -TERM "$(cat "$OUT/node.pid")" 2>/dev/null && sleep 6
SID=$(cat "$OUT/soak.sid" 2>/dev/null)
if [ -n "$SID" ]; then
  for sig in TERM KILL; do
    P=$(ps -eo pid=,sid= | awk -v s="$SID" '$2 == s {print $1}')
    [ -n "$P" ] && kill -$sig $P 2>/dev/null && sleep 3
  done
fi
[ -f "$OUT/pid" ] && kill -TERM -- -"$(cat "$OUT/pid")" 2>/dev/null
echo "stopped: $(grep -m1 'State' "$OUT/REPORT.md" 2>/dev/null)"
