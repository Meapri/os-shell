echo "power and media buttons"
quiet() { yes_ "$1" '! grep -q "^power" $O/probe.log'; }
lock; play; says 'media=1' "a player appears"; sleep .5
press media/play; yes_ "play/pause" 'grep -q PlayPause $O/player.log'; sleep .4; shot paused
press media/next; yes_ "next" 'grep -q Next $O/player.log'; sleep .4; shot long-title
press media/previous; yes_ "previous" 'grep -q Previous $O/player.log'
press power; says 'menu=1' "the power button opens a menu"; sleep .5; shot menu
press power; says 'menu=0' "and closes it"; press power; says 'menu=1' "again"
inject move 60 400 click; says 'menu=0' "a click beside it closes it"
press power; inject type 'ab<Esc>'; says 'menu=0 .*dots=0' "typing closes it, too"
press power; inject type 'ab'; press power; inject type '<Esc>'; says 'menu=0 .*dots=2' "Escape closes it, and leaves the password alone"; inject type '<Esc>'
press power; press media/next; says 'menu=0' "nothing behind it is clicked"
quiet "none of this does anything"
press power; press power/reboot; saw probe "^power reboot" "restart"; says 'menu=0' "and it is closed"
press power; press power/suspend; saw probe "^power suspend" "sleep"
press power; press power/off; saw probe "^power poweroff" "shut down"
kill $PLAYER; says 'media=0' "the card leaves with its player"
sleep .6; away; still "at rest afterwards"
hyprctl dispatch 'hl.dsp.window.close()' > /dev/null; yes_ "closing leaves" '! kill -0 $pid_probe 2>/dev/null'
