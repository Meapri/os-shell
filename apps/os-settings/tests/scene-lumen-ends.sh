. /tmp/tests/helpers.sh; echo "os-settings: Lumen ID, tests, failures and the list of faces"
F=/tmp/fake
[ -e /tmp/fakebin/pkexec ] || { echo "this machine has no /usr/local/bin/lumen-id to stand in for"; return; }
says_() { local line=$1; TRIES=${3:-80} says "$line" "$2"; }
echo '[{"id":"face-1","label":"기본 얼굴","createdAt":1798600000,"samples":5},{"id":"face-2","label":"추가 얼굴 1","createdAt":1798686400,"samples":5}]' > $F/lumen.profiles
SETTLE=1.2; settings --section lumen --light
press "인식 테스트"; says_ "scan=done .*알아봤어요" "a test recognizes the face"; sleep 1.2; away; shot lumen-light-test
press "lumen/완료" 1; sleep .4; echo not_recognized > $F/lumen.end
press "인식 테스트"; says_ "scan=failed .*달라요" "or says that it is another one"
echo timeout > $F/lumen.end; press "lumen/닫기" 1; sleep .3; press "다른 외모 추가"; says_ "scan=failed .*찾지 못했어요" "says when there was no face"; away; sleep .4; shot lumen-light-failed
rm $F/lumen.end; echo 1 > $F/lumen.hold; press "lumen/다시 시도" 1; says_ "scan=scanning step=1/5 face=1" "and tries again"; press "lumen/취소" 1
echo silent > $F/lumen.end; press "다른 외모 추가"; says_ "scan=failed" "notices when the program dies"; press "lumen/닫기" 1; rm $F/lumen.end
sleep .4; away; shot lumen-light-card
press "추가 얼굴 1"; uncalled "delete" "deleting asks first"; press "물음/삭제" 1; called "pkexec /usr/local/bin/lumen-id delete --id face-2 --json" "then deletes only that one"
yes_ "it is gone from the list" '[ -z "$(where "추가 얼굴 1")" ] && [ -n "$(where "기본 얼굴")" ]'
press "Lumen ID 사용"; called "pkexec /usr/local/bin/lumen-id disable --json" "switches off"
quit; never probe "failed to|rror" "without errors"
