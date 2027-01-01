# Dedicated verification of taskbar window thumbnail preview (Aero Peek)
echo "Bar Window Preview (Aero Peek)"
glassed() { hyprctl repl "return hl.plugin.lumen_glass.stats().$1" | tail -1 | tr -d '"'; }
part() { grim -g "$2" "$O/$1.png"; }
preview() { st .surfaces.barPreview.mapped; }
agentd; shell
window org.gnome.TextEditor "회의 메모" light; put org.gnome.TextEditor 640 60 580 430
window kitty "프로젝트 셸"; put kitty 90 130 660 420
inject move 640 300; settle

# 1. Hover non-running pinned app (Firefox at 567, 772): text tooltip, no preview
inject move 567 772; sleep .6
is "non-running app keeps text tooltip" "$(preview)" false

# 2. Hover running single-window app (kitty at 639, 772): preview opens as Clear Liquid Glass
inject move 639 772; sleep .8
is "single-window preview opens" "$(preview)" true
is "preview is compositor glass" "$(glass barPreview)" active
part preview-1win "400,520 480x280"
rest "while single-window preview rests" 3

# 3. Open second kitty window -> hover kitty -> two side-by-side cards
inject move 640 300; sleep .4
is "preview closes on leave" "$(preview)" false
window kitty "두 번째 터미널"; put kitty 260 200 540 340
first=$(hyprctl -j clients | jq -r 'map(select(.title == "프로젝트 셸"))[0].address')
second=$(hyprctl -j clients | jq -r 'map(select(.title == "두 번째 터미널"))[0].address')
# Focus second window first so we can test clicking first window card
hyprctl dispatch focuswindow "address:$second" >/dev/null; sleep .2

inject move 639 772; sleep .8
is "two-window preview opens" "$(preview)" true
is "two-window preview is glass" "$(glass barPreview)" active
part preview-2win "340,520 600x280"

# 4. Bridge pointer UP from bar into card #1 (left card around x=530, y=660)
inject move 639 750 move 530 660; sleep .45
is "preview stays open when pointer enters card" "$(preview)" true
part preview-2win-hover "340,520 600x280"
rest "while hovering card inside preview" 3

# 5. Click card #1 -> focuses first kitty window and closes preview
inject click; sleep .5
is "clicking preview card focuses that window" "$(hyprctl -j activewindow | jq -r .address)" "$first"
is "clicking preview card closes preview" "$(preview)" false

# 6. Hover again, bridge to card #2 close button (top-right of right card) and close it
inject move 639 772; sleep .8
is "preview reopens cleanly" "$(preview)" true
# Right card spans roughly x=641..845, y=593..739; close button is at top-right ~(831, 606)
inject move 639 750 move 742 666; sleep .25
inject move 831 606; sleep .25
part preview-close-hover "340,520 600x280"
inject click; sleep .5
is "close button closes second window" "$(hyprctl -j clients | jq -r 'map(select(.class == "kitty")) | length')" 1
is "preview stays open with remaining window" "$(preview)" true
part preview-after-close "400,520 480x280"

inject move 640 300; sleep .45
is "preview closes after leaving" "$(preview)" false
is "no plate, no error, nothing refused" "$(glassed plates) $(glassed gl_errors) $(glassed rejected) $(glassed fill_failures)" "0 0 0 0"
rest "after preview closes" 3
clean
