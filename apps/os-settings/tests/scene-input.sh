. /tmp/tests/helpers.sh; echo "os-settings: trackpad, keyboard and hanul-ime by mouse"
lua=~/.config/hypr/config/inputs.lua; cp $lua /tmp/before.lua
changed() { diff /tmp/before.lua $lua | grep '^>' | sed 's/^> *//'; }
settings --section trackpad; sleep .5
yes_ "looking changes nothing" 'cmp -s /tmp/before.lua $lua && [ ! -s /tmp/fake/calls ]'
press "3손가락 드래그"; sleep .5; yes_ "3-finger drag" '[[ $(changed) == "drag_3fg = 0,"* && $(changed | wc -l) = 1 ]]'
yes_ "Hyprland took it over" '[[ $(option input:touchpad:drag_3fg) == *"\"int\":0"* ]]'
press "3손가락 드래그"; sleep .5; yes_ "and back, byte for byte" 'cmp -s /tmp/before.lua $lua'
press "탭 앤 드래그"; sleep .5; yes_ "tap and drag" '[[ $(changed) == "tap_and_drag = true,"* && $(changed | wc -l) = 1 ]]'; press "탭 앤 드래그"
press "포인터 속도/100%"; sleep .9; yes_ "pointer speed" '[[ $(changed) == "local POINTER_SPEED  = 1.60 --"* && $(changed | wc -l) = 1 ]]'
away; shot trackpad-saved
press section/input 1; sleep .5
press "반복 시작까지/500ms"; sleep .5; yes_ "repeat delay" '[[ $(option input:repeat_delay) == *"\"int\":500"* ]] && grep -q "repeat_delay = 500," $lua'
press "반복 속도/초당 40회"; sleep .5; yes_ "repeat rate" 'grep -q "repeat_rate = 40," $lua'; away; shot input-saved
sed -i 's/repeat_rate = 40/repeat_rate = 33/' $lua; sleep .6; shot input-own-value
press "자동 시작"; called "systemctl --user disable hanul-ime.service"; press "자동 시작"; called "systemctl --user enable hanul-ime.service"
mode() { ~/.local/bin/hanul-ctl status; }; press "한/영 전환"; yes_ "the real hanul-ime switches" '[[ $(mode) == *hangul* ]]'; away; shot ime-hangul
press "다시 시작"; called "systemctl --user restart hanul-ime.service"
uncalled fcitx "fcitx5 is left alone"; yes_ "and has no autostart file" '[ ! -e ~/.config/autostart ]'
rest probe "idle after all this" 2
quit; never probe "failed|rror" "without errors"
yes_ "everything on the screen could be drawn" '! grep -q "no Vulkan implementation" $O/probe.log'
