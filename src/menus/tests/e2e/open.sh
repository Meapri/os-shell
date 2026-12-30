echo "Every panel fades in once: no look finds it without its glass until it is closed"
. /tmp/e2e/common.sh
for panel in start control launcher session; do
    for i in 1 2 3 4 5 6 7; do say d "open $panel" 0; steady 1 "$panel, opening $i"; say d "close $panel" .45; done
done
bye
