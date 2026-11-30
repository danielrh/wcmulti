# waits until the machine is mostly idle (>= 60% of all cores idle in three 5 s samples in a row), then runs "$@"
idle() { read -r _ a b c d e f g h _ < /proc/stat; echo $((a+b+c+d+e+f+g+h)) $((d+e)); }
ok=0
while [ $ok -lt 3 ]; do
  read t1 i1 < <(idle); sleep 5; read t2 i2 < <(idle)
  pct=$(( 100 * (i2 - i1) / (t2 - t1) ))
  if [ $pct -ge 60 ]; then ok=$((ok+1)); else ok=0; fi
done
echo "idle gate passed at $(date +%T) ($pct% idle)"
"$@"
