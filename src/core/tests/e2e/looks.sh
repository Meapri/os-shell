echo "every surface over a white and a black window"
shell; say "poll 0"; say "osd-hold 0"
for ground in "ffffff light" "000000 dark"; do
    read -r color tone <<< "$ground"
    window ground-$tone "$tone" $color
    # The theme says the opposite: only the backdrop can have chosen the tone
    [ $tone == light ] && theme dark || theme light
    for app in org.kde.dolphin kitty unknown.app; do window $app "$app" $color; ctl parkActiveToBubble > /dev/null; done
    ctl volumeUp > /dev/null; sleep .5
    AFTER=.9 inject move 1248 400; shot looks-$tone-bubbles
    is "bubbles take on $tone" "$(field bubbles tone)" $tone; readable "bubble" bubbles 1248 338
    is "the tip takes on $tone" "$(field tooltip tone)" $tone
    is "the OSD takes on $tone" "$(field osd tone)" $tone; readable "OSD" osd 640 712
    AFTER=1 inject move 300 300
    IFS=, read -r x y w h <<< "$(active)"; right=$((x + w))
    AFTER=.6 inject move $((right - 41)) $((y + 5)); AFTER=.9 inject move $((right - 57)) $((y + 20)); AFTER=.6 inject move $((right - 180)) $((y + 76))
    is "the controls take on $tone" "$(field controls tone)" $tone; readable "controls" controls $((right - 160)) $((y + 194))
    shot looks-$tone-controls; crop looks-$tone-controls-near "$((right - 240)),$y 240x220" 4
    AFTER=1 inject move 300 300; ctl setSnapPreview left > /dev/null; sleep .5
    is "the preview takes on $tone" "$(field snap tone)" $tone; shot looks-$tone-snap
    rest "$tone, OSD, bubbles, controls and preview" 3
    ctl setSnapPreview none > /dev/null
    while ctl popLastBubble > /dev/null 2>&1; do sleep .1; done; sleep .3
done
