echo "OSD on every ground"
shell; say "osd-hold 0"; theme dark
ctl volumeMute > /dev/null; sleep .6; crop osd-muted "490,674 300x76"
ctl brightnessUp > /dev/null; sleep .6; crop osd-brightness "490,674 300x76"
theme light
for i in 1 2 3 4 5 6; do ctl volumeUp > /dev/null; done; sleep .5; crop osd-repeat "490,674 300x76"
# The glass follows the window behind it, not the theme. Between the two tones lumen-glass keeps the one it has, and
# how well that reads is its choice: there the contrast is only told.
for color in ffffff 000000 808080 e03020 1060d0; do
    window org.kde.dolphin $color $color; hyprctl dispatch 'hl.dsp.window.fullscreen({ mode = "maximized" })' > /dev/null
    for mode in light dark; do
        theme $mode; crop osd-$mode-on-$color "490,674 300x76" 4
        case $color in ffffff | 000000) readable "$mode theme, on $color" osd 640 696;; *) told "$mode theme, on $color" osd 640 696;; esac
    done
done
