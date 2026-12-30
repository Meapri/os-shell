echo "os-ctl ui peek-bar reveals a hidden bar for a moment"
echo '{"version":1,"edge":"bottom","autoHide":true,"windowControlsCorner":"right"}' > ~/.local/state/quickshell-bar-prefs.json
bar() { st '[.surfaces.bar.mapped, .surfaces.barSensor.mapped] | map(tostring) | join(" ")'; }
ms() { echo $(( ($(date +%s%N) - $1) / 1000000 )); }
peeks() { # LABEL SHORTEST LONGEST COMMAND...   how long the bar is on the screen, in ms from the command's start
    local label=$1 least=$2 most=$3 began=$(date +%s%N) took; shift 3
    "$@" > /tmp/reply 2>&1 || bad "$label" "$(cat /tmp/reply)"
    TRIES=10 yes_ "$label: it comes" '[ "$(bar)" = "true false" ]' bar
    [ -z "${SHOT:-}" ] || { sleep .7; shot "$SHOT"; }
    until [ "$(bar)" = "false true" ] || (( $(ms $began) > most )); do sleep .02; done; took=$(ms $began)
    expect "$label: it leaves by itself after $took ms" $(( took >= least && took <= most ))
    is "$label: only the sensor is left" "$(bar)" "false true"
}
shell; window work "작업 창"; put work 100 60 1080 700; inject move 640 300
yes_ "hidden at first" '[ "$(bar)" = "false true" ]' bar; settle; shot hidden
SHOT=peeked peeks "os-ctl ui peek-bar" 2000 3500 ~/.local/bin/os-ctl ui peek-bar; is "what os-ctl says" "$(jq -c .peeked /tmp/reply)" true
rest "after a peek" 5
peeks "peekBar 600" 600 1400 ctl peekBar 600
peeks "peekBar 1, as 200" 200 1000 ctl peekBar 1
ctl peekBar 1200 > /dev/null; sleep .3; peeks "one more while it is up" 1500 2600 ctl peekBar 1500
is "nonsense is refused" "$(ctl peekBar soon 2>&1)" "error usage: peekBar [ms]"; is "and shows nothing" "$(bar)" "false true"
is "no popup opened" "$(open_)" ""
is "the setting is as it was" "$(jq -c .autoHide ~/.local/state/quickshell-bar-prefs.json)" true
rest "after all of them" 5
clean
