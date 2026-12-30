echo "Text fields at rest"
. /tmp/e2e/common.sh
for panel in launcher start; do
  say d "open $panel" .7; inject type 'ki'; say d "field $panel"; saw d "active=1 blinks=1" "$panel: the caret blinks"
  sleep 11; say d "field $panel"; saw d "active=1 blinks=0" "$panel: and settles after ten seconds"; still $panel "$panel with its field focused" 3
  say d "close $panel" .6
done
bye
