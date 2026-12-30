echo "power and media buttons"
quiet() { yes_ "$1" '! grep -q "^power" $O/probe.log'; }
lock; play; says 'media=1' "a player appears"; sleep .5
press media/play; yes_ "play/pause" 'grep -q PlayPause $O/player.log'; sleep .4; shot paused
press media/next; yes_ "next" 'grep -q Next $O/player.log'; sleep .4; shot long-title
press media/previous; yes_ "previous" 'grep -q Previous $O/player.log'
open_power; shot power; press power/off; says 'hint=\[한 번 더 누르면 종료\]' "the first click asks"; away; sleep .3; shot confirm
quiet "and does nothing"
sleep 3.6; says 'hint=\[\]' "it is forgotten after four seconds"
press power/off; press power/reboot; says 'hint=\[한 번 더 누르면 다시 시작\]' "another button asks again"
quiet "and does nothing either"
press power/reboot; saw probe "^power reboot" "the second click restarts"
open_power; press power/suspend; saw probe "^power suspend" "sleep, too"
kill $PLAYER; says 'media=0' "the card leaves with its player"
sleep .6; away; still "at rest afterwards"
hyprctl dispatch 'hl.dsp.window.close()' > /dev/null; yes_ "closing leaves" '! kill -0 $pid_probe 2>/dev/null'
