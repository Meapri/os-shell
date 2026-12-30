echo "OSD on every ground"
shell; say "osd-hold 0"; theme dark
ctl volumeMute > /dev/null; sleep .6; crop osd-muted "500,630 280x90"
ctl brightnessUp > /dev/null; sleep .6; crop osd-brightness "500,630 280x90"
theme light
for i in 1 2 3 4 5 6; do ctl volumeUp > /dev/null; done; sleep .5; crop osd-repeat "500,630 280x90"
# On the hardest grounds: a white and a black window behind it
window org.kde.dolphin white ffffff; sleep .3; crop osd-light-on-white "500,630 280x90"; readable "light theme, primary ink, white window" 09090b 640 662; readable "light theme, secondary ink, white window" 27272a 640 662; theme dark; crop osd-dark-on-white "500,630 280x90"; readable "dark theme, primary ink, white window" fafafa 640 662; readable "dark theme, secondary ink, white window" e4e4e7 640 662
window org.kde.dolphin black 000000; hyprctl dispatch 'hl.dsp.window.fullscreen({ mode = "maximized" })' >/dev/null; sleep .3
crop osd-dark-on-black "500,630 280x90"; readable "dark theme, primary ink, black window" fafafa 640 662; readable "dark theme, secondary ink, black window" e4e4e7 640 662; theme light; crop osd-light-on-black "500,630 280x90"; readable "light theme, primary ink, black window" 09090b 640 662; readable "light theme, secondary ink, black window" 27272a 640 662
