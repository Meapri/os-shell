echo "lumen-id costs nothing at rest, and little in motion"
leave() { say probe quit .2; wait $pid_probe 2>/dev/null || true; }
lock --lumen-id scanning; away; sleep .5
before=$(ticks probe); sleep 2; load=$(( ($(ticks probe) - before) * 100 / (2 * $(getconf CLK_TCK)) ))
expect "scanning takes $load % of one core" "$load <= 40"; leave
for mode in matched-hold:matched matched-wait:matched not-recognized:not_recognized timeout:timeout unavailable:hidden; do
    lock --lumen-id "${mode%:*}"; away; says "lumenId=${mode#*:}" "${mode%:*}"; sleep 1.6; still "${mode%:*}"; leave
done
never probe "failed|rror" "without errors"
