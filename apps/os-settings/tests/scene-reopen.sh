. /tmp/tests/helpers.sh; echo "os-settings: closed and opened again at once"
# A launch never fails on a window that is on its way out, and the next one can always be reached
windows() { hyprctl clients -j | grep -c '"class": "os-settings"'; }
S=/tmp/os-settings; lost=0 deaf=0; $S > $O/reopen.log 2>&1 & last=$!; TRIES=100 until_ '[ $(windows) = 1 ]'
for i in $(seq 12); do
    $S --toggle 2>> $O/reopen.log || lost=$((lost + 1)); sleep 0.0$((i % 4)); $S > $O/reopen-$i.log 2>&1 & next=$!
    TRIES=100 until_ '! kill -0 $last 2>/dev/null'; sleep .4; if kill -0 $next 2>/dev/null; then last=$next; else
        cat $O/reopen-$i.log; lost=$((lost + 1)); $S > $O/reopen.log 2>&1 & last=$!; sleep .6; fi
    TRIES=30 until_ '$S --section sound' 2>> $O/reopen.log; [ "$(windows)" = 1 ] || deaf=$((deaf + 1))
done
expect "every launch opens a window ($lost lost)" "$lost == 0"; expect "and there is only ever one ($deaf times more)" "$deaf == 0"
$S --toggle; TRIES=100 until_ '! pgrep -x os-settings > /dev/null'; yes_ "the last one leaves no socket" '[ ! -e $XDG_RUNTIME_DIR/os-settings.sock ]'
# Told to close before it has drawn anything
kept=0; for i in $(seq 8); do
    $S > $O/early.log 2>&1 & last=$!; TRIES=100 until_ '[ -S $XDG_RUNTIME_DIR/os-settings.sock ]'; sleep 0.0$((i % 4))
    [ $((i % 2)) = 0 ] && kill -TERM $last || $S --toggle; TRIES=40 until_ '! kill -0 $last 2>/dev/null' || { kept=$((kept + 1)); kill -9 $last; }
done; expect "closing while it starts is heard ($kept kept open)" "$kept == 0"
