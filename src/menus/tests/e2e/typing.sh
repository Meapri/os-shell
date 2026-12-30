echo "Typing through the real hanul-ime, keyboard navigation"
. /tmp/e2e/common.sh
/tmp/test_window kitty "프로젝트 셸" 20242c & sleep .5
DOWN="hold 108 20" UP="hold 103 20"
echo " Start menu"
say d "open start"; shown start
inject type '<Hangul>gksrmf'; say d "field start"; saw d "text=\[한\] preedit=\[글\] active=1" "한글 in the search field"
shot start-korean .4
inject type '<Esc>'; hidden start
say d "open start" .6; inject type 'rtr'; say d "field start"; saw d "\[ㄱㅅㄱ\]|\[ㄱㅅ\] preedit=\[ㄱ\]" "a second opening still types Hangul"
shot start-choseong .3
inject type '<Enter>'; sleep .5; calls "gnome-calculator" "and ㄱㅅㄱ finds 계산기, which Enter starts"; hidden start
say d "open start" .6; inject type 'dkssud<Enter>'; saw d "action openQuickAgent.*안녕" "nothing matches: Enter asks the agent, the last syllable included"
say d "open start" .6; inject type '<Hangul>fire'
inject $DOWN sleep 60 type '<Enter>'; saw d "action openQuickAgent.*fire" "Down reaches the agent row"
say d "open start" .6; inject type 'fire<Enter>'; sleep .3; calls "firefox" "Enter starts the best match"
say d "open start" .6; inject move 384 340 sleep 100 click; sleep .5; calls "firefox" "a click on a tile starts it"; hidden start
say d "open start" .6; inject move 924 765 sleep 60 click; saw d "action togglePanel" "the power button opens the session menu"; hidden start; say d "close session"
say d "open start" .6; inject move 884 765 sleep 60 click; saw d "action openSettings" "the gear opens the settings"; hidden start
say d "open start" .6; : > /tmp/fake/calls; /tmp/bin/uiui-inject move 580 342 sleep 60 move 586 344 sleep 900 & sleep .5; shot start-hover .1
inject type '<Enter>'; sleep .4; calls "kitty" "the pointer selects what it is over"; wait $!; hidden start
echo " Launcher"
say d "open launcher"; shown launcher
inject type '<Hangul>gksrmf'; say d "field launcher"; saw d "text=\[한\] preedit=\[글\] active=1" "한글 in the launcher"
inject type '<Hangul><Esc>'; hidden launcher
say d "open launcher" .5; inject type '1280x1.5'; shot launcher-calculator .4; inject type '<Enter>'; sleep .4; calls "wl-copy.*1920" "1280x1.5: Enter copies 1920"; hidden launcher
say d "open launcher" .5; inject type 'kitty'; shot launcher-window .5; inject type '<Enter>'; sleep .4; hyprctl activewindow | grep -q "프로젝트" && ok "Enter focuses the open window" || bad "Enter focuses the open window" "$(hyprctl activewindow | head -2)"
: > /tmp/fake/calls
say d "open launcher" .5; inject type 'firefox<Enter>'; sleep .4; calls firefox "Enter starts an application"; hidden launcher
say d "open launcher" .5; inject type 'firefox' $UP sleep 60 type '<Enter>'; saw d "action openQuickAgent.*firefox" "Up wraps to the agent row"
bye
