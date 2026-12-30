# Coordinates shared only by the start scenes. The sheet is 496 x 620, 16 from the screen's side and 12 above the bar.
. /tmp/e2e/common.sh
START=16 CANVAS=$((800 - BAR_DEPTH - 12 - 620)) PINS=${PINS:-1} # rows of four pinned apps
at() { # NAME [INDEX [RESULT_COUNT]]
    local i=${2:-0} n=${3:-6} x=$START y=$((CANVAS + 84)) list
    list=$((PINS > 0 ? 28 + 92 * PINS - 8 + 24 : 0)) # what is above the title of all apps
    local found=$((48 * (n > 0 ? n : 1)))
    case "$1" in
        pin) echo $((x + 69 + 114 * (i % 4))) $((y + 58 + 92 * (i / 4))) ;;
        app) echo $((x + 200)) $((y + list + 52 + 48 * i)) ;;
        gap) echo $((x + 300)) $((y + 14)) ;;
        start-settings) echo $((x + 382)) $((CANVAS + 44)) ;;
        start-lock) echo $((x + 422)) $((CANVAS + 44)) ;;
        start-power | clear) echo $((x + 462)) $((CANVAS + 44)) ;;
        result) echo $((x + 200)) $((y + 24 + 48 * i)) ;;
        more) echo $((x + 462)) $((y + 24 + 48 * i)) ;;
        ask) echo $((x + 300)) $((y + found + 32)) ;;
        action) echo $((x + 100 + 130 * i)) $((y + found + 84)) ;;
        *) echo "No Start Menu target named $1" >&2; return 1 ;;
    esac
}
