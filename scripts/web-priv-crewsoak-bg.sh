#!/bin/bash
# Privateer's crew soak started on its own (scripts/web-priv-crewsoak.sh, PRIVTESTRIG.md): detached from the terminal or
# session that starts it, so it runs its hours to the end whatever happens to them.  Its folder is
# <reports>/crewsoak-<UTC date-time>/ with REPORT.md rewritten after every cycle (and a status line once a minute), and
# <reports>/README.md lists every run there.
#
#   scripts/web-priv-crewsoak-bg.sh [reports folder, default ./reports]
#     HOURS= (default 4), STOP= (default 0: findings counted, the soak goes on), LAG= / JITTER= (default a player's
#     link, 20-250 and 0-100 ms; LAG= JITTER= empty for none), and every other setting of web-priv-crewsoak.sh
#   Stop it: scripts/web-priv-crewsoak-stop.sh <its folder>
set -u
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
REPORTS=$(realpath -m "${1:-$PWD/reports}")
export OUT="$REPORTS/crewsoak-$(date -u +%Y%m%d-%H%M)"
mkdir -p "$OUT"
export HOURS=${HOURS:-4} STOP=${STOP:-0} LAG=${LAG-20-250} JITTER=${JITTER-0-100}
cd "$ROOT"
LIMIT=$(awk "BEGIN { print int(($HOURS * 60 + 50) * 60) }")
REAP="$ROOT/retrovega/tests/release/reap.py"       # (Chrome's orphans reaped: the sandbox's PID 1 does not)
if [ -f "$REAP" ]; then CMD=(python3 "$REAP" "$LIMIT" scripts/web-priv-crewsoak.sh); else CMD=(scripts/web-priv-crewsoak.sh); fi
setsid nohup "${CMD[@]}" > "$OUT/console.log" 2>&1 < /dev/null &
echo $! > "$OUT/pid"
echo "soak started for $HOURS hours (pid $(cat "$OUT/pid")): $OUT/REPORT.md"
echo "stop it: $ROOT/scripts/web-priv-crewsoak-stop.sh $OUT"
