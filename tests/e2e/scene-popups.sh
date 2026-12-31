echo "One popup at a time, Hangul in every field, the ring, the overview and the settings"
agentd; shell; window work "작업 창"; put work 200 120 700 420
fresh() { : > $O/engine.log; }
# The syllables have to arrive at the engine: field, input method, both panels and the daemon in one go
asks() { # LABEL KEYS SYLLABLES
    fresh; do_ toggleStartMenu; yes_ "$1: the start menu is open" '[ "$(open_)" = startMenu ]'; sleep .3
    inject type "$2"; sleep .3; shot "typed-$4"; inject type '<Enter>'
    yes_ "$1: Enter hands it to the Quick Agent" '[ "$(open_)" = quickAgent ]'; sleep .4; inject type '<Enter>'
    yes_ "$1: the engine reads \"$3\"" 'grep -q "'"$3"'" $O/engine.log' 'tail -c 300 $O/engine.log'
    inject type '<Esc>'; yes_ "$1: Escape closes it" '[ -z "$(open_)" ]'; sleep .3
}
asks "first opening" '<Hangul>dkssudgktpdy' 안녕하세요 1
do_ toggleStartMenu; sleep .4; inject type 'gksrmf'; sleep .3; shot typed-closed; do_ toggleStartMenu; yes_ "typed 한글 and closed again" '[ -z "$(open_)" ]'; sleep .3
asks "second opening" 'ekgoddldi' 다행이야 2
asks "third opening" 'whgdkTdjdy' 좋았어요 3
do_ toggleLauncher; sleep .4; inject type 'rkatkgody'; sleep .3; shot launcher; fresh; inject type '<Enter>'; sleep .4; inject type '<Enter>'
yes_ "the launcher after the start menu" 'grep -q 감사해요 $O/engine.log' 'tail -c 300 $O/engine.log'; inject type '<Esc>'; sleep .3

echo " Mutually exclusive"
for pair in toggleStartMenu:startMenu toggleLauncher:launcher toggleControlCenter:controlCenter toggleQuickAgent:quickAgent toggleAgentHub:agentHub \
    toggleSessionMenu:sessionMenu "openOverview all:overview" "openSpatialRing 640 400:spatialRing" toggleAppDrawer:startMenu; do
    do_ ${pair%%:*}; sleep .1; is "${pair%%:*}" "$(open_)" "${pair##*:}"
done
do_ toggleAppDrawer; sleep .5; is "and none" "$(open_)$(st '[.surfaces | to_entries[] | select(.value.mapped) | .key] | join(" ")')" "wallpaper bar"
do_ openSpatialRing 640 400; sleep .4; shot ring; inject type '<Esc>'; sleep .5; is "Escape closes the ring" "$(open_)" ""

echo " A click beside a popup"
for panel in toggleStartMenu toggleControlCenter toggleLauncher toggleQuickAgent toggleAgentHub toggleSessionMenu; do
    do_ $panel; sleep .5; inject move 640 30 move 642 32 click; sleep .3; is "closes $panel" "$(open_)" ""; [ -z "$(open_)" ] || do_ $panel; sleep .3
done
do_ toggleStartMenu; sleep .5; inject move 434 722 click; is "a click inside does not" "$(open_)" startMenu
do_ toggleLauncher; sleep .3; is "the launcher shortcut switches to it" "$(open_)" launcher; do_ toggleLauncher; sleep .3; is "and closes it" "$(open_)" ""
do_ toggleStartMenu; sleep .1; do_ toggleStartMenu; sleep .05; do_ toggleStartMenu; sleep .5; inject move 434 722 click; is "opened again while it faded: still above" "$(open_)" startMenu; do_ toggleStartMenu
sleep 1; is "nothing stays over the desktop" "$(hyprctl layers | grep -c os-click-catcher)" 0

echo " A bar that hides itself"
prefs() { echo "{\"version\":1,\"edge\":\"bottom\",\"autoHide\":$1,\"windowControlsCorner\":\"right\"}" > ~/.local/state/prefs.new; mv ~/.local/state/prefs.new ~/.local/state/quickshell-bar-prefs.json; }
bar() { st '[.surfaces.bar.mapped, .surfaces.barSensor.mapped] | map(tostring) | join(" ")'; }
prefs true; yes_ "leaves a workspace with windows" '[ "$(bar)" = "false true" ]' bar; rest "hidden" 3
do_ toggleControlCenter; sleep 3.2; is "stays while a popup is open" "$(bar)" "true false"; shot autohide-popup; do_ toggleControlCenter; yes_ "and leaves after it" '[ "$(bar)" = "false true" ]' bar
inject move 640 700 move 640 799; yes_ "the pointer at the edge brings it" '[ "$(bar)" = "true false" ]' bar; inject move 640 300; prefs false; yes_ "always there again" '[ "$(bar)" = "true false" ]' bar

echo " Settings"
do_ toggleControlCenter; sleep .3; do_ toggleSettings; yes_ "the real os-settings opens" '[ -n "$(address os-settings)" ]'; is "and the popup is gone" "$(open_)" ""
sleep 1; is "it keeps its own size" "$(box os-settings | cut -d' ' -f3,4)" "880 600"; shot settings
button() { local x y w h; read -r x y w h <<< "$(box os-settings)"; inject move $((x + w - $1 - 1)) $((y + 38)) move $((x + w - $1)) $((y + 38)) click; sleep .6; } # FROM THE RIGHT
at=$(box os-settings); button 68; yes_ "its maximize button fills the room above the bar" '[ "$(box os-settings)" = "0 0 1280 744" ]' 'box os-settings'; shot settings-maximized
button 68; yes_ "and gives the old box back" '[ "$(box os-settings)" = "$at" ]' 'box os-settings'
button 104; yes_ "its minimize button parks it" '[ "$(hyprctl -j clients | jq -r ".[] | select(.class == \"os-settings\") | .workspace.name")" = special:bubble ]'
do_ popLastBubble; yes_ "and it comes back to its place" '[[ $(where os-settings) == [1-5] && "$(box os-settings)" = "$at" ]]' 'box os-settings'
do_ toggleSettings; yes_ "the same command closes it" '[ -z "$(address os-settings)" ]'
sleep .4; is "no zombie is left" "$(ps -eo stat,comm | grep -c '^Z')" 0
clean
