# Sourced after uiui-linux's own lib.sh (start, say, inject, saw, never, rest, …).
INTO=agent
# A mouse that stays plugged in, as on a desk: each inject brings its own and takes it away again, and a click where
# the last one was would then reach nobody.
inject move 20 20 sleep 600000 > /dev/null 2>&1 &
daemon() { FAKE_ENGINE_LOG=$O/engine.log python3 -I /tmp/os-agentd > $O/agentd.log 2>&1 & daemon=$!; sleep .8; }
backdrop() { # a window over the whole space, with a picture and some text to see through the glass
    DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent kitty -o background_image=/tmp/wallpaper.png -o background_image_layout=cscaled -o background_tint=0 -o cursor_blink_interval=0 \
        -o allow_remote_control=no -o update_check_interval=0 -o font_size=13 --class backdrop --title "작업 창" \
        sh -c 'printf "\n\n  os-shell / src / agent\n  빌드가 끝났어요. 경고 0개, 오류 0개\n"; printf "\033[?25l"; exec sleep 600' > $O/kitty.log 2>&1 &
    sleep 1.5
}
theme() { # light | dark, for the compositor's glass and the panels
    echo "$1" > ~/.local/state/system-theme; hyprctl eval 'require("config.lumenglass").sync()' > /dev/null; say agent "$1" .5
}
snap() { say agent snapshot "${1:-.2}"; }
field() { recent agent | sed -n "s/.*$1=\[\([^]]*\)\].*/\1/p" | head -1; }
until_saw() { # PATTERN SECONDS LABEL   takes snapshots until one matches
    local n; for n in $(seq $(( $2 * 5 ))); do snap .2; recent agent | grep -qE -- "$1" && { ok "$3"; return; }; done
    bad "$3" "wanted /$1/, got: $(recent agent | tr '\n' ';')"
}
shot() { grim -s 1.5 ${2:+-g "$2"} "$O/$1.png"; }
layers() { hyprctl layers | grep -c "namespace: $1"; }
gone() { local n; for n in $(seq 15); do [ $(layers os-) = 0 ] && break; sleep .1; done; expect "no surface" $(( $(layers os-) == 0 )); } # once faded out
fds() { ls -l /proc/$pid_agent/fd | grep -c socket; }
address() { hyprctl clients -j | python3 -c 'import json,sys; print(next((c["address"] for c in json.load(sys.stdin) if c["class"]==sys.argv[1]), ""))' "$1"; }
mapped() { local n; for n in $(seq 50); do [ -n "$(address "$1")" ] && break; sleep .1; done; sleep .5; } # CLASS   waits for the window
to_space() { hyprctl dispatch "hl.dsp.window.move({ workspace = $2, follow = false, window = \"address:$(address "$1")\" })" > /dev/null; sleep .5; }
where() { hyprctl clients -j | python3 -c 'import json,sys; print(next((c["workspace"]["id"] for c in json.load(sys.stdin) if c["class"]==sys.argv[1]), 0))' "$1"; }
ticker() { # a window that never stops changing
    DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent kitty -o update_check_interval=0 --class ticker --title "빌드 로그" \
        sh -c 'n=0; while :; do n=$((n+1)); echo "[$n] c++ -O3 -c source_$n.cpp"; sleep .1; done' > $O/ticker.log 2>&1 & tick=$!; sleep 1.2; to_space ticker 91
}
engine() { if grep -qzE -- "$1" $O/engine.log; then ok "$2"; else bad "$2" "$(tail -c 400 $O/engine.log | tr '\n' ';')"; fi; }
gpu() { # KiB of GPU memory the panels' process holds, each DRM client counted once
    cat /proc/$pid_agent/fdinfo/* 2>/dev/null | awk '/^drm-client-id/ {id=$2; fresh=!(id in seen); seen[id]=1} /^drm-(total|resident)-(vram|system|gtt|memory|stolen)/ && fresh {k=$1; if (k ~ /total/) n+=$2*($3=="MiB"?1024:1)} END {print n+0}'
}
is() { if [ "$2" = "$3" ]; then ok "$1"; else bad "$1" "wanted $2, got $3"; fi; } # LABEL WANTED GOT
lumen() { # STAT   a number of the glass plugin's
    hyprctl eval "local f = io.open('/tmp/lumen', 'w'); f:write(tostring(hl.plugin.lumen_glass.stats().$1)); f:close()" > /dev/null; cut -d. -f1 /tmp/lumen
}
# Where things are at 1280x800 points. The Quick Agent's sheet is 734..1082 wide and the hub's 160..1120; both end at 744.
row() { echo $(( 223 + $1 * 46 )); } # INDEX   the middle of a task in the hub, from the top; at x=230
PLUS="773 705" FIELD="920 705" SEND="1043 705"                       # the Quick Agent's composer
WINDOW="1039 504" CLIPBOARD="1039 576"                               # its switches, while + is open
CLAUDE="900 654" CODEX="964 654"                                    # and engines
HUB_NEW="368 176" HUB_FIELD="900 705" HUB_SEND="1081 705"             # the hub's, with or without a space beside it
lane() { echo "$([ $1 = deep ] && echo 855 || echo 789) $(( 744 - $2 + 32 ))"; } # fast|deep HEIGHT   the sheet's
IDLE=181 CHOOSING=348 ANSWERED=430                                   # the sheet's heights
glass_clean() { is "no GL errors" 0 "$(lumen gl_errors)"; is "nothing refused" 0 "$(lumen rejected)"; is "no plates" 0 "$(lumen plates)"; is "every fill worked" 0 "$(lumen fill_failures)"; }
