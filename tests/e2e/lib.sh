# Sourced by the sandbox before a scene. The shell is only ever reached through os-shell-ctl and real input.
O=/tmp/out; pass=0; fail=0
ok() { echo "  ok    $1"; pass=$((pass + 1)); }
bad() { echo "  FAIL  $1   $2"; fail=$((fail + 1)); }
expect() { if (( $2 )); then ok "$1"; else bad "$1" "($2)"; fi; }
is() { if [[ "$2" == "$3" ]]; then ok "$1"; else bad "$1" "got <$2>, wanted <$3>"; fi; } # LABEL GOT WANTED
until_() { local i; for i in $(seq "${TRIES:-50}"); do eval "$1" && return 0; sleep .1; done; return 1; }
yes_() { if until_ "$2"; then ok "$1"; else bad "$1" "$2: $(eval "${3:-true}")"; fi; } # LABEL CONDITION [WHAT TO SHOW]

ctl() { ~/.local/bin/os-shell-ctl "$@"; }
do_() { ctl "$@" > /tmp/reply 2>&1 || bad "os-shell-ctl $*" "$(cat /tmp/reply)"; } # a command that has to work
st() { ctl status | sed 's/^ok //' | jq -r "$1"; }                                 # a jq filter over the status
open_() { st '.open | join(" ")'; }
frames() { st .surfaces."$1".frames; }
glass() { st .surfaces."$1".glass; }
inject() { /tmp/bin/uiui-inject "$@"; sleep "${AFTER:-.15}"; }
shot() { grim "$O/$1.png"; }

shell() { # ARGS...   starts the shell and waits until wallpaper and bar are on the screen
    local began=$(date +%s%N)
    ~/.local/bin/os-shell "$@" > $O/shell${RUN:-}.log 2>&1 & SHELL_PID=$!
    for _ in $(seq 1500); do
        [[ $(st '[.surfaces.wallpaper.frames, .surfaces.bar.frames] | min' 2> /dev/null) =~ ^[1-9] ]] && break
        kill -0 $SHELL_PID 2> /dev/null || { bad "the shell starts" "$(tail -5 $O/shell${RUN:-}.log)"; return 1; }
        sleep .01
    done
    STARTED_MS=$(( ($(date +%s%N) - began) / 1000000 ))
}
settle() { local a b=x i; for i in $(seq 40); do a=$(st '.frames'); [ "$a" = "$b" ] && return; b=$a; sleep .3; done; }
helpers() { # what the shell keeps running
    local all=$(pgrep -af 'fake/events|hanul-ctl watch') names=() # first, or it finds what comes after the pipe
    [[ $all == *fake/events* ]] && names+=("pactl subscribe"); [[ $all == *"hanul-ctl watch"* ]] && names+=("hanul-ctl watch")
    (IFS=,; echo "${names[*]}")
}
gone() { # SIGNAL|quit LABEL   the shell ends by itself, at once, with status 0 and nothing left behind
    local began=$(date +%s%N) code=0
    if [ "$1" = quit ]; then do_ quit; else kill -"$1" $SHELL_PID; fi
    wait $SHELL_PID || code=$?
    is "$2: exit status after $(( ($(date +%s%N) - began) / 1000000 )) ms" $code 0
    expect "$2: no socket left" $(( $([ -e "$XDG_RUNTIME_DIR/os-shell.sock" ]; echo $?) ))
    is "$2: no surface left" "$(hyprctl layers | grep -c 'namespace: os-')" 0
    is "$2: no helper process left" "$(helpers)" ""
    SHELL_PID=
}
clean() { # the log has nothing but what is named here
    local odd=$(grep -vE "${EXPECTED:-^$}" $O/shell${RUN:-}.log | head -3)
    if [ -z "$odd" ]; then ok "nothing in the shell's log"; else bad "nothing in the shell's log" "$odd"; fi
}

# Context switches of all threads of the shell, and its CPU ticks, as the kernel counts them
switches() { awk '/ctxt_switches/ {n += $2} END {print n + 0}' /proc/$SHELL_PID/task/*/status; }
ticks() { awk '{print $14 + $15}' /proc/$SHELL_PID/stat; }
clear_of_minute() { local s=$((10#$(date +%S))); (( s + $1 >= 58 )) && sleep $((62 - s)); true; } # the clock ticks then
rest() { # LABEL SECONDS
    local n=${2:-3}; settle; clear_of_minute $((n + 2)); sleep .4
    local f=$(st .frames); sleep .3; local s=$(switches) t=$(ticks); sleep "$n"
    local ds=$(( $(switches) - s )) dt=$(( $(ticks) - t )) df=$(( $(st .frames) - f ))
    if (( ds == 0 && dt == 0 && df == 0 )); then ok "$1: 0 frames, 0 wakeups, 0 CPU ticks in $n s"
    else bad "$1" "$df frames, $ds wakeups, $dt ticks in $n s"; fi
}
memory() { awk '/^Rss:/ {r=$2} /^Pss:/ {p=$2} /^Private_/ {u+=$2} END {printf "RSS %.1f MiB, PSS %.1f MiB, private %.1f MiB", r/1024, p/1024, u/1024}' /proc/$SHELL_PID/smaps_rollup; }
gpu() { # KiB of GPU memory the process holds, each DRM client counted once
    cat /proc/$SHELL_PID/fdinfo/* 2> /dev/null | awk '/^drm-client-id/ {id=$2; fresh=!(id in seen); seen[id]=1} /^drm-resident-/ && fresh {n+=$2*($3=="MiB"?1024:1)} END {print n+0}'
}

window() { # CLASS TITLE [light]   a terminal full of text, floating as windowrules.lua wants it
    local bg='#18181b' fg='#e4e4e7' n=$(hyprctl -j clients | jq length); [ "${3:-}" = light ] && bg='#ffffff' fg='#18181b'
    DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent kitty --config NONE --class "$1" --title "$2" -o background=$bg -o foreground=$fg \
        -o font_size=11 -o update_check_interval=0 -o cursor_blink_interval=0 -o confirm_os_window_close=0 \
        python3 -I /tmp/e2e/fill.py > /dev/null 2>&1 &
    until_ '[ $(hyprctl -j clients | jq length) -gt '$n' ]' || bad "window $1" "did not open"; sleep .5
}
ticker() { # a window that never stops changing. kitty and GTK stop when they are hidden, whatever the rules say
    DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent alacritty --class "$1" --title "$2" -o font.size=11 \
        -e sh -c 'n=0; while :; do n=$((n+1)); printf "\033[3%dm[%d]\033[0m c++ -O3 -c source_%d.cpp -o build/source_%d.o\n" $((n % 7 + 1)) $n $n $n; sleep .1; done' > /dev/null 2>&1 &
    until_ '[ -n "$(address '"$1"')" ]' || bad "window $1" "did not open"; sleep .4
}
address() { hyprctl -j clients | jq -r --arg c "$1" 'map(select(.class == $c))[0].address // ""'; }
where() { hyprctl -j clients | jq -r --arg c "$1" 'map(select(.class == $c))[0].workspace.id // ""'; }
box() { hyprctl -j clients | jq -r --arg c "$1" 'map(select(.class == $c))[0] | (.at + .size) | map(tostring) | join(" ")'; }
outer() { local x y w h; read -r x y w h <<< "$(box $1)"; hyprctl decorations "address:$(address $1)" | grep -q Titlebar && { y=$((y - 38)); h=$((h + 38)); }; echo $x $y $w $h; } # with the titlebar of the window-buttons plugin
to_space() { hyprctl dispatch "hl.dsp.window.move({ workspace = $2, follow = false, window = \"address:$(address "$1")\" })" > /dev/null; sleep .5; }
put() { # CLASS X Y W H
    local w="window = \"address:$(address "$1")\""
    hyprctl dispatch "hl.dsp.window.resize({ x = $4, y = $5, $w })" > /dev/null; hyprctl dispatch "hl.dsp.window.move({ x = $2, y = $3, $w })" > /dev/null
    [ -z "${SHELL_PID:-}" ] || ctl syncWindows > /dev/null; sleep .2 # Hyprland does not tell
}
theme() { system-theme "$1"; until_ '[ "$(st .theme)" = '"$1"' ]'; sleep "${2:-.7}"; }
agentd() { FAKE_ENGINE_LOG=$O/engine.log python3 -I ~/.local/bin/os-agentd > $O/agentd.log 2>&1 & until_ '[ -S $XDG_RUNTIME_DIR/os-agentd.sock ]'; }
ask() { python3 -I /tmp/e2e/ask.py "$1"; } # a task for the hub, as another client of the daemon
tray() { python3 -I /tmp/e2e/tray.py "$1" "$2" "$O/tray.log" > $O/tray.err 2>&1 & }
finish() {
    [ -z "${SHELL_PID:-}" ] || { kill -0 "$SHELL_PID" 2> /dev/null && gone TERM "the end" || bad "the shell died" "$(tail -3 $O/shell${RUN:-}.log)"; }
    kill -0 "$HPID" 2> /dev/null && ok "the compositor is still alive" || bad "the compositor died" ""
    echo "$pass passed, $fail failed"; kill "$HPID" 2> /dev/null; exit $((fail > 0))
}
