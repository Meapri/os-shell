echo "across a minute"
lock; away; settle_minute 55; sleep .5
a=$(stat probe presents); s=$(switches probe); sleep $((61 - $(date +%-S))).5; w=$(( $(switches probe) - s )); b=$(stat probe presents)
echo "        $((b - a)) frame(s), $w context switches in all"
says "time=$(date +%-I:%M) " "the clock follows"
expect "with one frame" "$b - $a == 1"
