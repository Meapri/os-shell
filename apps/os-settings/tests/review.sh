# Sourced by the four scene-review-*.sh: every section, and what opens over the window, for eyes.
# THEME dark|light, SIZE 880x600|760x480. Not part of the nine behavior scenes.
. /tmp/tests/helpers.sh; echo "os-settings: visual review, $THEME, $SIZE"
F=/tmp/fake; W=${SIZE%x*} H=${SIZE#*x}
echo '[{"id":"face-1","label":"기본 얼굴","createdAt":1798600000,"samples":5},{"id":"face-2","label":"안경 쓴 모습","createdAt":1798686400,"samples":5}]' > $F/lumen.profiles
echo 2 > $F/lumen.hold; echo $THEME > ~/.local/state/system-theme
snap() { away; sleep .5; grim -g "$X,$Y ${W}x$H" "$O/$1.png"; }
settings --section appearance
if [ $SIZE != 880x600 ]; then
    hyprctl dispatch "hl.dsp.window.resize({ x = $W, y = $H })" > /dev/null; sleep .6
    read -r X Y < <(hyprctl clients -j | tr -d ' \n' | sed -E 's/.*"at":\[([0-9]+),([0-9]+)\].*/\1 \2/')
fi
says "size=$SIZE" "the window is $SIZE"
for s in appearance windows network bluetooth sound trackpad input lumen power agent about; do
    /tmp/os-settings --section $s; says "section=$s" "$s"; sleep .5; snap $s
    # What does not fit is looked at, too
    inject hold 107 30; sleep .7; snap $s-end
done
/tmp/os-settings --section appearance; sleep .3; press "화면 밝기 값" 1; sleep .5; snap wheel; inject type '<Esc>'; sleep .7
if [ -e /tmp/fakebin/pkexec ]; then
    /tmp/os-settings --section lumen; sleep .5
    press "안경 쓴 모습" 1; sleep .5; snap question; inject type '<Esc>'; sleep .7
    press "다른 외모 추가"; says "scan=scanning step=2/5 face=1" "enrollment"; sleep .8; snap enroll
    press "lumen/취소" 1; sleep .6
fi
/tmp/os-settings --section appearance; sleep .4; inject hold 15 30; inject hold 15 30; sleep .3; snap focus
quit; never probe "failed|rror" "without errors"
