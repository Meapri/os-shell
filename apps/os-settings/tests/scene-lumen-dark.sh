. /tmp/tests/helpers.sh; echo "os-settings: Lumen ID in the dark"
F=/tmp/fake
[ -e /tmp/fakebin/pkexec ] || { echo "this machine has no /usr/local/bin/lumen-id to stand in for"; return; }
says_() { local line=$1; TRIES=${3:-80} says "$line" "$2"; }
echo '[{"id":"face-1","label":"기본 얼굴","createdAt":1798600000,"samples":5}]' > $F/lumen.profiles
echo dark > ~/.local/state/system-theme; echo 2 > $F/lumen.hold
settings --section lumen
press "다른 외모 추가"; says_ "scan=scanning step=2/5" "in the dark"; sleep .8; away; shot lumen-dark-enrolling
press "lumen/취소" 1; sleep .5; away; shot lumen-dark-card; rm $F/lumen.hold
press "다른 외모 추가"; says_ "scan=done" "and finished there"; sleep 1.4; away; shot lumen-dark-done
rest probe "idle once it is finished" 2
quit; yes_ "everything on the screen could be drawn" '! grep -q "no Vulkan implementation" $O/probe.log'
