echo "The start menu at rest: no frames and no wakeups in any view"
. /tmp/e2e/start-places.sh
say d "open start" .6; inject hold 42 20; sleep 11; still start "the pins" 3
/tmp/bin/uiui-inject move $(at pin 2) sleep 5900 & resting=$!
sleep 1.8; still start "a stationary pointer over an app" 3; wait "$resting"
say d "close start" .6; say d "open all" 12; still start "all apps" 3
inject type 'fi'; say d "field start"; saw d "active=1 blinks=1" "the caret blinks while typing"
sleep 11.5; say d "field start"; saw d "active=1 blinks=0" "the caret settles"; still start "a search" 3
say d "close start" .8; still start "closed" 2
bye
