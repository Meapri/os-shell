echo "The start menu: one card of glass, its page, search, keys and rest"
. /tmp/e2e/start-places.sh
FIREFOX=1 TAB="hold 15 20" LEFT="hold 105 20" RIGHT="hold 106 20" DOWN="hold 108 20" UP="hold 103 20"
chosen() { : > /tmp/fake/calls; say d "open ${3:-start}" .6; inject $1 type '<Enter>'; sleep .3; calls "$2" "$4"; hidden start; } # KEYS APP VIEW LABEL
echo " Glass"
say d "open start" 0; steady 1 "from the first look on"
inject $TAB & steady 1 "to all apps"; inject type 'k' & steady 1 "to the search"; inject hold 14 20 & steady 1 "back to the page"
say d "close start" .05; say d "open start" .1; say d "close start" .05; say d "open start" 0; steady 1 "opened again while it faded"
say d "close start" .5
echo " Keys"
chosen "$RIGHT $RIGHT $LEFT" dolphin start "the arrows: the second app"
chosen "$DOWN $UP" firefox start "down a row and up again"
chosen "$TAB $TAB" firefox start "Tab goes to all apps and back"
say d "open all" .6; shot start-opened-all 0; inject $UP; sleep .3; shot start-up-to-pins 0; inject $(for i in $(seq 9); do echo $DOWN sleep 40; done); shot start-all-end .6
/tmp/bin/uiui-inject move $(at pin 7) wheel 5 sleep 700; shot start-all-wheel .5; cards 1 "a page that scrolls leaves the glass alone"; inject type '<Esc>'; hidden start
say d "open start" .6; inject type '/'; sleep .3; say d "field start"; saw d "text=\[\]" "a slash only goes to the field"; inject type 'fi'; say d "field start"; saw d "text=\[fi\]" "which is there already"
inject move $(at clear) sleep 60 click; sleep .2; say d "field start"; saw d "text=\[\] .*active=1" "the cross empties it"
echo " Pointer"
inject move $(at gap) click; shown start
inject type 'xqxq'; sleep .3; shot start-ask 0; inject move $(at ask 0 0) sleep 60 click; saw d "action openQuickAgent \[xqxq\]" "the agent's row"; hidden start
say d "open start" .6; inject type 'fi'; sleep .2; shift_enter; saw d "action openQuickAgent \[fi\]" "and Shift+Enter"; hidden start
say d "open start" .6; shift_enter; saw d "action openQuickAgent \[\]" "also without a word"; hidden start
say d "open start" .6; inject type 'firefox'; : > /tmp/fake/calls; shot start-actions .3; inject move $(at action 1 $FIREFOX) sleep 60 click; sleep .3; calls "firefox.*new-window" "an app's own action"; hidden start
say d "open start" .6; inject type 'firefox'; sleep .3; inject move $(at action 0 $FIREFOX) sleep 60 click; saw d "launch floating firefox" "as a small window"; hidden start
say d "open start" .6; inject move $(at start-lock) sleep 60 click; hidden start; sleep .3; calls "lock" "the lock"
bye
