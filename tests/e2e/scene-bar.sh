# The bar as its user meets it: cards of glass with the desktop between them, lenses that follow the pointer and what
# is in use, menus, and every edge. THEME=dark for the dark pictures.
echo "The bar: cards of glass, lenses, menus and all four edges"
glassed() { hyprctl repl "return hl.plugin.lumen_glass.stats().$1" | tail -1 | tr -d '"'; }
part() { grim -g "$2" "$O/$1.png"; } # NAME "X,Y WxH"
right() { /tmp/bin/uiui-inject press right sleep 40 release right; sleep .6; }
menu() { st .surfaces.barMenu.mapped; }
space() { hyprctl -j activeworkspace | jq .id; }
agentd; shell; tray dropbox Dropbox
window org.gnome.TextEditor "회의 메모" light; put org.gnome.TextEditor 640 60 580 430; window kitty "프로젝트 셸"; put kitty 90 130 660 420
inject move 640 300; settle; is "glass by the compositor" "$(glass bar)" active; shot desktop; part bar "0,690 1280x110"

echo " Under the pointer"
a=$(frames bar); inject move 540 740 move 552 768; sleep .9; expect "a lens and a tooltip come" $(( $(frames bar) > a + 5 )); part hover "0,690 1280x110"
rest "while the pointer rests on an app" 3
a=$(frames bar); inject move 596 768; sleep .6; expect "the lens slides on" $(( $(frames bar) > a + 5 )); is "still all glass" "$(glass bar)" active

echo " Workspaces"
inject move 120 768 click; yes_ "a click on the third" '[ "$(space)" = 3 ]' space; inject wheel -1; yes_ "a notch back" '[ "$(space)" = 2 ]' space; inject wheel -1; yes_ "and another" '[ "$(space)" = 1 ]' space
inject move 264 768 click; yes_ "the overview" '[ "$(open_)" = overview ]' open_; inject type '<Esc>'; yes_ "and away" '[ -z "$(open_)" ]' open_; sleep .3

echo " Apps"
window kitty "둘째 창"; put kitty 300 200 500 300; first=$(hyprctl -j clients | jq -r 'map(select(.title == "프로젝트 셸"))[0].address')
inject move 640 768; right; is "the menu of an app with two windows" "$(menu)" true; is "is glass as well" "$(glass barMenu)" active
inject move 650 560 move 651 556; sleep .4; part menu "360,480 640x320"; rest "with the menu open" 3
inject type '<Esc>'; yes_ "Escape closes it" '[ "$(menu)" = false ]' menu; sleep .3
inject move 640 768; right; inject hold 108 30 hold 28 30; yes_ "its first row leads to that window" '[ "$(hyprctl -j activewindow | jq -r .address)" = '"$first"' ]' 'hyprctl -j activewindow | jq -r .title'

echo " Between and beside the cards"
do_ toggleStartMenu; sleep .5; is "the start menu" "$(open_)" startMenu; inject move 380 768 click; yes_ "a click on the open desktop closes it" '[ -z "$(open_)" ]' open_
inject move 1112 799 click; yes_ "the edge below the status belongs to it" '[ "$(open_)" = controlCenter ]' open_; inject click; yes_ "and once more" '[ -z "$(open_)" ]' open_; sleep .3
inject move 1279 799 click; yes_ "the corner shows the desktop" '[[ $(where kitty) != 1 ]]' 'where kitty'; inject click; yes_ "and brings it back" '[ "$(where kitty)" = 1 ]' 'where kitty'
inject move 784 768 click; yes_ "the agent button opens quickAgent" '[ "$(open_)" = quickAgent ]' open_; inject type '<Esc>'; sleep .4

echo " At work"
ask "기다려 줘"; sleep .8; inject move 640 300; settle; part working "0,690 1280x110"; is "the grown card is glass" "$(glass bar)" active
put kitty 20 560 1240 238; settle; part over-a-window "0,690 1280x110"

echo " Every edge"
prefs() { echo "{\"version\":1,\"edge\":\"$1\",\"autoHide\":false,\"windowControlsCorner\":\"right\"}" > ~/.local/state/prefs.new; mv ~/.local/state/prefs.new ~/.local/state/quickshell-bar-prefs.json; sleep 1; settle; }
for edge in left right top bottom; do prefs $edge; is "$edge: glass, and the screen's room" "$(glass bar) $(hyprctl -j monitors | jq -c '.[0].reserved')" "active $(case $edge in left) echo '[56,0,0,0]' ;; right) echo '[0,0,56,0]' ;; top) echo '[0,56,0,0]' ;; *) echo '[0,0,0,56]' ;; esac)"; shot edge-$edge; done
is "no plate, no error, nothing refused" "$(glassed plates) $(glassed gl_errors) $(glassed rejected) $(glassed fill_failures)" "0 0 0 0"
rest "afterwards" 4
clean
