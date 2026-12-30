# The start menu for a human to look at: each of its views, under the pointer, and on the way in
. /tmp/e2e/start-places.sh
say d "open start"; shot start-$THEME .9; cards 1 "the card is the compositor's glass"
/tmp/bin/uiui-inject move $(at pin 2) sleep 60 move $(by 5 4 $(at pin 2)) sleep 1500 & sleep .7; shot start-hover-$THEME .1; wait $!
inject hold 15 20; shot start-all-$THEME .8
inject move 300 5
inject type 'fi'; shot start-search-$THEME .8; cards 1 "also in the search"
inject hold 108 20 hold 108 20; shot start-second-$THEME .3
inject type 'xq'; shot start-nothing-$THEME .8
say d "close start" .5; bye
