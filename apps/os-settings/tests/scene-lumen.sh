. /tmp/tests/helpers.sh; echo "os-settings: Lumen ID by mouse, with a drawn face"
F=/tmp/fake
[ -e /tmp/fakebin/pkexec ] || { echo "this machine has no /usr/local/bin/lumen-id to stand in for"; return; }
says_() { local line=$1; TRIES=${3:-80} says "$line" "$2"; }
settings --section lumen --light
press "얼굴 등록"; says_ "scan=scanning step=[0-5]/5 face=1" "a click opens the sheet, and the face is seen"
yes_ "pkexec runs the enrollment" 'grep -qF "pkexec /usr/local/bin/lumen-id enroll --label 기본 얼굴 --json" $F/calls'
says_ "scan=done step=5/5" "all five steps arrive"; sleep 1.4; away; shot lumen-light-done
press "lumen/완료" 1; sleep .4; says "state [^=]*=[a-z]* dark=0 size=[0-9x]*$" "the sheet goes away"
yes_ "the face is listed" '[ -n "$(where "기본 얼굴")" ]'

echo 3 > $F/lumen.hold; press "다른 외모 추가"; says_ "scan=scanning step=3/5" "another face can be added"; sleep .8
yes_ "under its own name" 'grep -qF -- "--label 추가 얼굴 1" $F/calls'; away; shot lumen-light-enrolling
press "lumen/취소" 1; called "lumen-id camera off: hung up" "cancelling turns the camera off, though the program ignores signals"
sleep .4; says "size=[0-9x]*$" "and closes the sheet"; yes_ "nothing was added" '[ "$(grep -o face- $F/lumen.profiles | wc -l)" = 1 ]'
rest probe "idle after the camera" 2

: > $F/calls; press "다른 외모 추가"; says_ "scan=scanning step=[1-3]/5" "and again"
inject type '<Esc>'; called "lumen-id camera off: hung up" "Escape cancels too"; yes_ "without closing the window" running
: > $F/calls; press "다른 외모 추가"; says_ "scan=scanning step=[1-3]/5" "once more"
quit; called "lumen-id camera off: hung up" "closing the window turns the camera off"; yes_ "at once" '! running'
yes_ "everything on the screen could be drawn" '! grep -q "no Vulkan implementation" $O/probe.log'
