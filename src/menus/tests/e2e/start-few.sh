# Few pins of one's own: used and common apps fill the first two rows
mkdir -p ~/.local/state; echo '{"version":1,"pinned":["firefox","org.kde.dolphin","kitty","org.gnome.TextEditor","org.gnome.Calculator"]}' > ~/.local/state/os-shell-pinned.json
. /tmp/e2e/start-places.sh
say d "open start" 1; shown start; shot start-few 0; inject move $(at gap) click; shown start
inject hold 108 20 type '<Enter>'; hidden start
bye
