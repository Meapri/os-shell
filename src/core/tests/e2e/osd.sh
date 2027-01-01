echo "wallpaper and OSD"
shell; stats
is "wallpaper is up" "$(field wallpaper mapped)" 1
is "the OSD takes no memory before its first use" "$(field osd mapped)" 0
hyprctl layers | grep -E "os-" | sed 's/^/        /'
rest "wallpaper alone"
before=$(field state gpu); echo "        GPU memory: $before KiB"
sleep .3; is "volumeUp" "$(ctl volumeUp)" ok; sleep .5
is "the OSD is shown" "$(field osd shown)" 1
is "on compositor glass" "$(field osd glass)" active
echo "        GPU memory with OSD: $(field state gpu) KiB"
sleep 1.6; is "hidden after 1.6 s" "$(field osd shown)$(field osd mapped)" 00
is "without its swapchain" "$(field osd images)" 0
sleep .5; after=$(field state gpu); echo "        GPU memory after: $after KiB (UiUi keeps a shown surface's pipelines)"
ctl volumeUp > /dev/null; sleep 2.6; is "a second round leaves nothing more" "$(field state gpu)" "$after"
is "nothing left in the plugin" "$(glassed active_surfaces)" 0
rest "after the OSD"
say "osd-hold 0"
ctl volumeUp > /dev/null; sleep .8; shot wallpaper-osd-light; crop osd-light "490,686 300x76"
rest "with the OSD in view"
theme dark; shot wallpaper-osd-dark; crop osd-dark "490,686 300x76"
rest "dark, with the OSD in view"
