echo "Session menu"
. /tmp/e2e/common.sh

# The 328 x 356 surface is centered. Rows of 48 begin at 72, with a gap of 20 above the three that end the session.
choice() { echo 640 $((222 + 72 + 48 * $1 + ($1 > 1 ? 20 : 0) + 24)); }
session_updates() {
    stats session
    recent d | sed -n 's/^stats .* updates=\([0-9]*\).*/\1/p' | tail -1
}
no_session_end() {
    if grep -qE 'systemctl (poweroff|reboot)|uwsm stop' /tmp/fake/calls; then
        bad "$1" "$(tail -4 /tmp/fake/calls)"
    else
        ok "$1"
    fi
}

say d "open session"; shown session; inject move 640 600; sleep .8
before=$(session_updates); still session "settled session menu" 4
is "the session surface presents no more frames" "$(session_updates)" "$before"
cards 1 "one session card"
inject type '<Esc>'; hidden session
say d "open session" .7; inject move $(choice 0) click; sleep .8; calls "hyprlock|lock-session" "lock"; hidden session
say d "open session" .7; inject type 's'; sleep .5; calls "systemctl.*suspend" "sleep with one shortcut"; hidden session

say d "open session" .7
inject hold 19 850; shown session; no_session_end "holding R cannot confirm a restart"
inject type '<Esc>'; shown session
inject type '4'; shown session; no_session_end "Escape cancels the pending action"
inject move $(choice 2) click; shown session
inject type 'r'; shown session; no_session_end "the inline cancel button disarms restart"
inject type 'o'; shown session; no_session_end "a different choice needs its own confirmation"
inject type '<Esc><Esc>'; hidden session

say d "open session" .7; twice move $(choice 4)
grep -q poweroff /tmp/fake/calls && bad "one click does not power off" "" || ok "one click does not power off"
shot session-confirm 0; wait $!; sleep .8; calls "systemctl.*poweroff" "the second one does"; hidden session
is "power off submitted exactly once" "$(grep -c 'systemctl.*poweroff' /tmp/fake/calls)" 1
bye
