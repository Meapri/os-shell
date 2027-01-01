. /tmp/tests/e2e/session-helpers.sh
echo "a window composing Hangul"
/tmp/hanul-ime 2> $O/ime.log & ime=$!; sleep .8
start back uiui-probe window
say back text; INTO=back inject type '<Hangul>gk'; say back field; saw back "preedit=\[하\]" "Hangul in the window"
desktop=$(pixel 640 60); shot desktop; files=$(ls -A $XDG_RUNTIME_DIR)
expect "the session is open" "$(locked) == 0"

echo "lock"
session "the compositor confirms ext-session-lock-v1" --mock-password secret --stats
yes_ "and tells os-lock" 'grep -q "^locked after" $O/probe.log'; echo "        $(grep '^locked after' $O/probe.log), without a shader cache"
closing_ms=$(awk '/^closing after/ {print $3; exit}' $O/probe.log)
locked_ms=$(awk '/^locked after/ {print $3; exit}' $O/probe.log)
expect "the entry cover runs before locking (${closing_ms:-?} -> ${locked_ms:-?} ms)" "${closing_ms:-0} > 0 && ${locked_ms:-0} - ${closing_ms:-0} >= 180"
says 'light=0 .*checking=0 .*unlocked=0 .*failures=0 dots=0' "dark, and empty"
sleep 1; away; settle_minute 45; shot locked-real-dark
expect "the window is covered" "$([[ $(pixel 640 60) != "$desktop" ]]; echo $((!$?)))"
still "locked"
echo "        memory: $(awk '/^Rss|^Pss:|^Private_Dirty/ {printf "%s %.1f MB  ", $1, $2 / 1024}' /proc/$pid_probe/smaps_rollup)"

echo "a second one"
frames=$(stat probe presents); began=$(date +%s%N)
/tmp/os-lock --mock-password other > $O/second.log 2>&1; code=$?; took=$(( ($(date +%s%N) - began) / 1000000 ))
expect "ends with $code in $took ms, silently" "$code == 0 && $took < 500 && $(wc -c < $O/second.log) == 0"
expect "the first one does not notice" "$(locked) == 1 && $(stat probe presents) == $frames"
/tmp/os-lock --mock-password "" > /dev/null 2>&1; expect "an empty mock password is refused" "$? == 2"
/tmp/os-lock --stats > /dev/null 2>&1; expect "--stats is not for real passwords" "$? == 2"

echo "stray signals"
for s in TERM INT HUP QUIT USR1 USR2 PIPE; do kill -$s $pid_probe; done; sleep .4
expect "it stays, and so does the lock" "$(kill -0 $pid_probe && echo 1) == 1 && $(locked) == 1"

echo "a wrong password"
shakes "the field shakes"
says 'checking=0 .*unlocked=0 .*failures=1 .*message=\[비밀번호가 올바르지 않습니다\]' "and says why"
inject type 'wrong<Enter>'; says 'unlocked=0 .*failures=2' "again"; sleep .6; shot locked-real-error
expect "still locked" "$(locked) == 1"

echo "a monitor plugged in while locked"
hyprctl output create headless SECOND > /dev/null; sleep 1.5; says 'screen SECOND shown=1' "is covered"
expect "and draws" "$(stat probe presents) > 0"
grim -o SECOND $O/second-monitor.png
hyprctl output remove SECOND > /dev/null; sleep .6; says 'screen SECOND shown=0' "and let go when unplugged"
expect "locked all along" "$(locked) == 1"

echo "the right password"
inject type 'secret<Enter>'
yes_ "unlocks" '(( $(locked) == 0 ))'; left 0 "os-lock ends"
expect "no process is left" "$(pgrep -xc os-lock) == 0"
expect "no socket or file but the lock file" "$([[ $(ls -A $XDG_RUNTIME_DIR | grep -v '^os-lock.lock$') == "$files" ]]; echo $((!$?)))"
expect "the desktop is back" "$([[ $(pixel 640 60) == "$desktop" ]]; echo $((!$?)))"
from[probe]=0; never probe "failed|rror|warning" "without errors"
say back field; grep '^field' $O/back.log | tail -1
never back "secret|nope|wrong|ㄴ|ㅈ" "nothing typed reached the window"
INTO=back inject type 'gksrmf'; say back field
# The input method keeps its mode per window
recent back | grep -q '글' || { INTO=back inject type '<Hangul>gksrmf'; say back field; }
saw back "한\] preedit=\[글\]" "and it composes Hangul again"

echo "light, right after"
session "locks again" --mock-password secret --stats --light
says 'light=1' "in light"; sleep 1; away; settle_minute 50; shot locked-real-light
inject type 'secret<Enter>'; yes_ "unlocks" '(( $(locked) == 0 ))'; left 0 "ends"
kill $ime
if grep -E '^(WARN|ERR|CRIT).*[Ll]ock' "$XDG_RUNTIME_DIR"/hypr/*/hyprland.log | grep .; then bad "Hyprland's log" "warns about a lock"; else ok "Hyprland has no warning about a lock"; fi
