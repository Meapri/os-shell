. /tmp/tests/helpers.sh; echo "os-settings: windows, agent, battery and session by mouse"
settings --section windows
press "기본 레이아웃/타일 분할"; yes_ "layout" '[[ $(option general:layout) == *dwindle* ]]'
press "창 스냅"; yes_ "snap" '[[ $(option general:snap:enabled) == *false* ]] && grep -q "\"windowSnap\":false" ~/.local/state/os-shell-prefs.json'
press "테두리 드래그 리사이즈"; yes_ "resize on border" '[[ $(option general:resize_on_border) == *false* ]]'
hyprctl reload > /dev/null; sleep .8; yes_ "both outlive a reload" '[[ $(option general:snap:enabled)$(option general:resize_on_border) == *false*false* ]]'; away; shot windows-changed
press section/agent 1; sleep 1.5
press "기본 엔진/Codex"; sleep .6; yes_ "default engine" 'grep -rq "\"defaultEngine\": *\"codex\"" ~/.config/os-agent'
~/.local/bin/os-ctl apps list > /dev/null 2>&1; press "최근 활동"; sleep .4; away; shot audit
pkill -f '^python3 .*os-agentd'; sleep .8; shot agent-offline; python3 ~/.local/bin/os-agentd > /tmp/out/agentd2.log 2>&1 & sleep 1.5; shot agent-back
press section/power 1; sleep .6
press "전원 프로필/고성능"; called "powerprofilesctl set performance"
press section/about 1; sleep .5
press "종료"; uncalled poweroff "power off asks first"; away; shot power-asks; sleep 4.2; press "종료"; uncalled poweroff "and forgets the question after 4 s"
sleep 4.3; press "다시 시작"; press "한 번 더 눌러 다시 시작"; called "systemctl reboot" "a second click restarts"
press "잠금"; sleep .3; called "hyprlock " "locks the screen"; sleep 3
rest probe "idle after all this" 2
quit; never probe "failed|rror" "without errors"
yes_ "everything on the screen could be drawn" '! grep -q "no Vulkan implementation" $O/probe.log'
