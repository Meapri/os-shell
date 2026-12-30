echo "The user's own configuration after the cutover"
agentd; shell; window work "작업 창"; put work 300 160 500 340
expect "the plugin draws the glass of the bar" $(( $([ "$(glass bar)" = active ]; echo $?) == 0 ))
hyprctl configerrors | grep -q . && [ "$(hyprctl configerrors | tr -d ' \n')" != "noerrors" ] && bad "no configuration errors" "$(hyprctl configerrors | head -3)" || ok "no configuration errors"
is "nothing calls the old shell" "$(grep -rl 'qs ipc' ~/.config/hypr | wc -l)" 0
# Under the PATH of the real session, which has no ~/.local/bin
missing=0; while read -r line; do
    env PATH=/usr/bin sh -c "$line" > /tmp/reply 2>&1 || { [ $? -eq 1 ] && grep -qE 'no (bubble|window|media)' /tmp/reply; } || { bad "$line" "$(cat /tmp/reply)"; missing=1; }; sleep .12
done < <(grep -rhoE 'shellCall \.\. "[^"]+"|os-shell-ctl [a-zA-Z]+( all)?' ~/.config/hypr/config/{binds,inputs}.lua | sed -E 's|shellCall .. "(.*)"|os-shell-ctl \1|; s|^|'"$HOME"'/.local/bin/|' | sort -u)
is "every command it sends is known" $missing 0; inject type '<Esc>'; sleep .3; do_ closeAppDrawer; [ -z "$(open_)" ] || inject type '<Esc>'; sleep .4
[ -z "$(address os-settings)" ] || do_ toggleSettings; until_ '[ -z "$(address os-settings)" ]'
[[ $(where work) == [1-5] ]] || do_ toggleShowDesktop; yes_ "and the window is back after all of them" '[[ $(where work) == [1-5] ]]' 'hyprctl -j clients | jq -c "map([.class, .workspace])"'
hyprctl dispatch "hl.dsp.focus({ window = \"address:$(address work)\" })" > /dev/null; put work 300 160 500 340; do_ syncWindows; sleep .3

inject hold 125 60; yes_ "Super on its own: start menu" '[ "$(open_)" = startMenu ]'; inject hold 125 60; yes_ "and once more" '[ -z "$(open_)" ]'; sleep .3
combo() { /tmp/bin/uiui-inject hold 125 400 & sleep .15; /tmp/bin/uiui-inject hold "$1" 30; wait $!; sleep .2; }
combo 30; is "Super+A" "$(open_)" controlCenter; combo 57; is "Super+Space" "$(open_)" launcher; combo 37; is "Super+K" "$(open_)" quickAgent
combo 15; is "Super+Tab" "$(open_)" overview; combo 53; is "Super+/" "$(open_)" spatialRing; inject type '<Esc>'; sleep .5

echo " Windows that move without Hyprland telling"
grip() { # LABEL   the grip under the window's right corner reacts to the pointer
    read -r x y w h <<< "$(box work)"; inject move 100 700; local a=$(frames windowControls); inject move $((x + w - 40)) $((y + 3)) move $((x + w - 41)) $((y + 4)); sleep .5
    expect "$1: controls at $((x + w)),$y" $(( $(frames windowControls) > a )); shot "controls-$2"; inject move 100 700; sleep .6
}
grip "at rest" 1
/tmp/bin/uiui-inject hold 125 1500 & sleep .15; /tmp/bin/uiui-inject move 500 300 press left move 520 310 sleep 40 move 560 330 sleep 40 move 640 380 sleep 60 release left; wait $!; sleep .4
expect "Super and the pointer move it ($(box work))" $(( $(box work | cut -d' ' -f1) != 300 )); grip "after a drag" 2
combo 105; sleep .8; is "Super+Left snaps it above the bar" "$(box work)" "0 0 640 744"; grip "after a snap" 3
/tmp/bin/uiui-inject move 500 300 press left sleep 40 release left; sleep .3
rest "with a floating window in focus" 4
clean
