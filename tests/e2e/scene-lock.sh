# Into the lock screen, with the real os-lock: the desktop makes way only where the session was open, everything else is
# covered at once, and all of it comes back. LANE: safe, screens, full, quick or hidden.
LANE=${LANE:-safe}; echo "Locking: $LANE"
locked() { hyprctl locked -j | grep -q true; }
glassed() { hyprctl repl "return hl.plugin.lumen_glass.stats().$1" | tail -1 | tr -d '"'; }
curtains() { hyprctl layers | grep -c 'namespace: os-lock-curtain'; }
plain() { DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent /usr/bin/kitty --config NONE --class $1 -o background=$2 -o cursor_blink_interval=0 -o confirm_os_window_close=0 sh -c 'printf "\033[?25l"; sleep 9999' > /dev/null 2>&1 & until_ '[ -n "$(address '$1')" ]'; sleep .6; }
start_() { ~/.local/bin/os-lock --mock-password secret --stats "$@" > $O/lock-$n.log 2> $O/lock-$n.err < <(sleep 12) & pid=$!; }
open_() { inject type 'secret<Enter>'; wait $pid; is "$1: opens" $? 0; sleep 1.2; settle; }
reds() { python3 -I -c 'import sys; d = open(sys.argv[1] + ".raw", "rb").read(); n, w, h, _ = map(int, open(sys.argv[1] + ".txt").readline().split()); s = w * h * 4
print(sum(max(r - g for r, g in zip(d[i * s + 2 : i * s + s : 404], d[i * s + 1 : i * s + s : 404])) > 60 for i in range(n)))' $1; } # frames with the red window
shell; plain red '#ff0000'; put red 100 60 1080 640; inject move 640 780; settle
n=warm; start_; yes_ "warm" locked; sleep 1.5; open_ warm
case $LANE in
safe)
  n=sleep; start_ --before-sleep; sleep 1.2; is "sleep: no show" "$(grep -c closing $O/lock-sleep.log)" 0; cat $O/lock-sleep.log; is "sleep: the curtain hangs" "$(curtains)" 1; open_ sleep
  n=dead; start_; sleep 1.5; kill -9 $pid; wait $pid 2>/dev/null; sleep .5; yes_ "dead: still locked" locked
  /tmp/bin/uiui-record 560 300 160 200 1.4 /tmp/again > /tmp/again.seen & rec=$!; until_ "grep -q recording /tmp/again.seen"
  n=again; start_; wait $rec; is "again: the desktop is not seen in between" "$(reds /tmp/again)" 0; rm -f /tmp/again.raw is "again: no show" "$(grep -c closing $O/lock-again.log)" 0; cat $O/lock-again.log; open_ again
  n=mid; start_; yes_ "mid: locked" 'locked && grep -q "^closing" $O/lock-mid.log'; sleep .08; kill -9 $pid; wait $pid 2>/dev/null; sleep .3
  is "mid: nothing covered it yet" "$(grep -c "^locked" $O/lock-mid.log)" 0; yes_ "killed in the middle: locked" locked
  n=back; start_; sleep 1; is "back: no show" "$(grep -c closing $O/lock-back.log)" 0; open_ back; shot back ;;
screens)
  hyprctl output create headless SECOND > /dev/null; sleep 2; settle
  n=two; start_; yes_ "two: locked" 'grep -q "^locked" $O/lock-two.log'; cat $O/lock-two.log; sleep 1.6; is "two: the covers are the curtains now" "$(curtains)" 2; grim -o SECOND $O/second.png; open_ two; shot two; grim -o SECOND $O/second-after.png
  hyprctl output remove SECOND > /dev/null; sleep 1
  hyprctl dispatch 'hl.dsp.dpms({ action = "disable" })'; sleep .5; n=off; start_; yes_ "off: locked" 'grep -q "^locked" $O/lock-off.log'; cat $O/lock-off.log; sleep .5; hyprctl dispatch 'hl.dsp.dpms({ action = "enable" })'; sleep 1; shot off; open_ off; shot off-after ;;
full)
  hyprctl dispatch 'hl.dsp.window.fullscreen({ mode = "fullscreen" })'; sleep .8; settle; shot full-before; n=full; start_; sleep 1.2; cat $O/lock-full.log; open_ full; shot full-after; rest full 2 ;;
quick) # into the lock while the last unlock still moves, and out of it at once
  for i in 1 2 3; do n=q$i; start_; yes_ "$n: locked" 'grep -q "^locked" $O/lock-$n.log'; inject type 'secret<Enter>'; wait $pid; is "$n: opens" $? 0; sleep .1$i; done; cat $O/lock-q*.log
  sleep 2; settle; shot quick; rest quick 3 ;;
hidden)
  echo '{"version":1,"edge":"bottom","autoHide":true,"windowControlsCorner":"right"}' > ~/.local/state/p; mv ~/.local/state/p ~/.local/state/quickshell-bar-prefs.json; sleep 3; settle; shot hidden-before
  n=hid; start_; sleep 1.2; sleep 3; open_ hidden; sleep 3; shot hidden-after; rest hidden 3
  ;;
esac
is "$LANE: nobody complains" "$(cat $O/lock-*.err)" ""
is "$LANE: no error" "$(glassed gl_errors) $(glassed rejected) $(glassed fill_failures)" "0 0 0"
clean
