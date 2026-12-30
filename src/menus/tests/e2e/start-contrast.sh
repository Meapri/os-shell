echo "Every ink of the start menu, 4.5:1 and more on the hardest backdrops"
. /tmp/e2e/common.sh; . /tmp/e2e/contrast-lib.sh
say d "toasts off"
for look in dark light; do
    hardest $look
    say d "open start"; up start; shot contrast-start-$look 0
    enough "$look: the heading" $P $(at gap)
    enough "the button beside it" $P $(by -28 0 $(at turn))
    enough "names of apps" $P $(by 40 46 $(at pin 1))
    enough "the placeholder" $S $(at field)
    enough "a round button" $P $(by 15 10 $(at start-settings))
    typed start fi; shot contrast-search-$look 0
    enough "what was typed" $P $(at field)
    enough "the selected result and its detail" $S $(by 180 0 $(at result))
    enough "another result and its detail" $S $(by 180 0 $(at result 1))
    enough "an action" $P $(by -52 0 $(at action))
    say d "close start" .5; kill $page; sleep .4
done
bye
