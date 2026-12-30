echo "Every ink of the start menu, 4.5:1 and more on the hardest backdrops"
. /tmp/e2e/start-places.sh; . /tmp/e2e/contrast-lib.sh
say d "toasts off"
GLASS=${GLASS:-dark}; hardest "$GLASS"
if [ "$GLASS" = dark ]; then P=f8faff S=e5edff C=e5f1ff TAB=ffffff; else P=0f1524 S=263149 C=0a2264 TAB=000000; fi
say d "open start"; up start; shot contrast-start-$GLASS 0
enough "the placeholder" $S $((START + 286)) $((CANVAS + 36))
enough "a button's symbol" $P $((START + 527)) $((CANVAS + 36))
enough "the quick agent shortcut" $C $((START + 400)) $((CANVAS + 36))
enough "names of apps" $P $(by 36 44 $(at pin 1))
enough "the selected app" $P $(by 36 44 $(at pin 0))
enough "the title of all apps" $TAB $((START + 353)) $((CANVAS + 91))
enough "the selected segment" $TAB $((START + 262)) $((CANVAS + 91))
enough "the page title" $P $((START + 92)) $((CANVAS + 91))
enough "the focused app" $P $((START + 645)) $((CANVAS + 210))
enough "last use and description" $S $((START + 650)) $((CANVAS + 234))
enough "opening the app" ffffff $((START + 480)) $((CANVAS + 277))
enough "desktop actions" $P $((START + 633)) $((CANVAS + 324))
typed start fi; shot contrast-search-$GLASS 0
enough "what was typed" $P $((START + 300)) $((CANVAS + 36))
enough "the selected result" $P $(by 150 -9 $(at result))
enough "its detail" $S $(by 150 9 $(at result))
enough "another result" $P $(by 150 -9 $(at result 1))
enough "its detail" $S $(by 150 9 $(at result 1))
enough "the agent's key" $C $(by 100 0 $(at ask))
inject type 'xqxq'; sleep .9; shot contrast-nothing-$GLASS 0
enough "no matches" $S $((START + 230)) $((FLOOR - 93))
enough "the agent's row, selected" $P $(by 200 0 $(at ask 0 0))
enough "its key" $C $(by 200 0 $(at ask 0 0))
bye
