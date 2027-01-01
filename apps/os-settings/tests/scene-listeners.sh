. /tmp/tests/helpers.sh; echo "os-settings: what it listens to, and for how long"
ime() { pgrep -fc "hanul-ctl watch"; }; audio() { pgrep -fc "tail -n0 -f"; } # which stands in for pactl subscribe
settings; yes_ "the first section listens to neither" '[ $(ime) = 0 ] && [ $(audio) = 0 ]'
press section/sound 1; yes_ "the sound is listened to where it is shown" '[ $(audio) = 1 ] && [ $(ime) = 0 ]'
echo 0.25 > /tmp/fake/sink.volume; echo "Event 'change' on sink #1" >> /tmp/fake/events; sleep .6; away; shot listeners-sound
press "음소거"; called "wpctl set-mute @DEFAULT_AUDIO_SINK@ 1"
press section/input 1; yes_ "the input method as well" '[ $(ime) = 1 ]'; yes_ "and the sound no longer" '[ $(audio) = 0 ]'
press "한/영 전환"; yes_ "which still answers" '[[ $(~/.local/bin/hanul-ctl status) == *hangul* ]]'; away; shot listeners-input
press section/windows 1; yes_ "then neither again" '[ $(ime) = 0 ] && [ $(audio) = 0 ]'
press section/bluetooth 1; yes_ "headsets have their own" '[ $(audio) = 1 ]'
press section/power 1; yes_ "which goes too" '[ $(audio) = 0 ]'
for s in sound input sound bluetooth input sound; do press section/$s 1; done; yes_ "one of each at most" '[ $(audio) = 1 ]'; sleep 2.5
yes_ "after going back and forth" '[ $(audio) = 1 ] && [ $(ime) = 0 ]'
fds() { ls /proc/$pid_probe/fd | wc -l; }; a=$(fds); for i in 1 2 3; do for s in input sound; do press section/$s 1; sleep 2.2; done; done
b=$(fds); expect "and no descriptor is left open ($a, $b)" "$b <= $a"
yes_ "nor a zombie" '[ -z "$(ps --ppid $pid_probe -o stat= | grep Z)" ]'
rest probe "idle after all this" 2
quit; yes_ "nothing is left when it is closed" '[ $(ime) = 0 ] && [ $(audio) = 0 ]'; never probe "failed|rror" "without errors"
for signal in TERM INT HUP; do
    settings --section sound; until_ '[ $(audio) = 1 ]'; kill -$signal $pid_probe
    yes_ "nor after SIG$signal" '! running && [ $(audio) = 0 ] && [ ! -e $XDG_RUNTIME_DIR/os-settings.sock ]'
done
