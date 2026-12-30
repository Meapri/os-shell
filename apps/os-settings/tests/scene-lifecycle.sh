. /tmp/tests/helpers.sh; echo "os-settings: one instance, keys, window"
S=/tmp/os-settings
settings --section 2
yes_ "a floating window of 880x600" '[[ $(hyprctl clients -j | tr -d " \n") == *"\"at\":[200,100],\"size\":[880,600]"* ]]'
yes_ "app id and title" '[[ $(hyprctl clients -j) == *"\"class\": \"os-settings\""*"\"title\": \"설정\""* ]]'
says "section=sound" "--section 2 opens 소리"
$S --section agent; code=$?; yes_ "a second launch ends at once" '[ $code = 0 ]'; sleep .4
says "section=agent" "and moves the window to its section"
yes_ "still one window" '[ $(hyprctl clients -j | grep -c "\"class\": \"os-settings\"") = 1 ]'
# Another window on top, then a plain launch
start other uiui-probe; sleep .8
yes_ "another window has the focus" '[[ $(hyprctl activewindow -j) == *uiui-probe* ]]'
$S; sleep .5; yes_ "a plain launch focuses the window" '[[ $(hyprctl activewindow -j) == *os-settings* ]]'
kill $pid_other; sleep .3
$S --section nowhere 2>/dev/null; code=$?; yes_ "an unknown section is refused" '[ $code = 2 ]'
$S --toggle; sleep .5; yes_ "--toggle closes it" '! running'
yes_ "its socket is gone" '[ ! -e $XDG_RUNTIME_DIR/os-settings.sock ]'
settings --toggle --section input; says "section=input" "--toggle opens it when it is closed"
inject type '<Left>'; inject hold 108 30; sleep .4; says "section=lumen" "Down goes to the next section"
inject hold 103 30; sleep .2; inject hold 103 30; sleep .4; says "section=trackpad" "Up goes back"
inject type '<Esc>'; sleep .5; yes_ "Escape closes it" '! running'
settings; kill -9 $pid_probe; sleep .3; settings; says "section=appearance" "opens after a crash"
press close 1; yes_ "the close button closes it" '! running'
settings; w='hl.dsp.window'; hyprctl dispatch "$w.move({ x = 20, y = 20 })" > /dev/null
hyprctl dispatch "$w.resize({ x = 760, y = 480 })" >/dev/null; sleep .8; hyprctl clients | grep -E "at:|size:"
says "size=760x480" "resizes to its minimum"; grim -g "$(hyprctl clients -j | tr -d ' \n' | sed -E 's/.*"at":\[([0-9]+),([0-9]+)\],"size":\[([0-9]+),([0-9]+)\].*/\1,\2 \3x\4/')" $O/small.png
hyprctl dispatch 'hl.dsp.window.float({ action = "off" })' > /dev/null; sleep .9; grim $O/tiled.png
say probe state; recent probe | grep state
rest probe "idle after resizing" 2
hyprctl dispatch 'hl.dsp.window.close()' > /dev/null; sleep .6; yes_ "the compositor can close it" '! running'
never probe "failed|rror" "without errors"
