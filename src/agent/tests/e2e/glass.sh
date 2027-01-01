echo "The glass itself, over plain gray"
daemon
DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent kitty -o background=#808080 -o cursor_blink_interval=0 -o update_check_interval=0 \
    --class gray sh -c 'printf "\033[?25l"; exec sleep 600' > $O/kitty.log 2>&1 & sleep 1.5
neutral() { # LABEL X Y   red, green and blue differ by no more than rounding, and a panel is not the bare backdrop
    local c=$(pixel $2 $3); local r=$((16#${c:0:2})) g=$((16#${c:2:2})) b=$((16#${c:4:2}))
    local d=$(( (r>g?r-g:g-r) > (g>b?g-b:b-g) ? (r>g?r-g:g-r) : (g>b?g-b:b-g) )); expect "$1 is colorless (#$c)" $((d <= 2 && ($2 < 90) == (r == 128)))
}
start agent os-shell-agent-harness; sleep .6; m0=$(gpu); inject move 20 20
neutral "the backdrop" 50 700; say agent quick 1.5; say agent quick-hide .5 # its first frame takes longer
for t in light dark; do
    theme $t; say agent quick 1; neutral "Quick Agent, $t" 1020 640; neutral "its field, $t" 1000 710; neutral "its send button, $t" 1043 692; say agent quick-hide .5
    say agent hub 1; neutral "Agent Hub, $t" 220 600; neutral "its page, $t" 1000 500; say agent hub-hide .5
done
echo "GPU memory"
ticker; say agent hub .5; open=; for _ in 1 2 3 4 5 6; do open="$open $(gpu)"; sleep .3; done; say agent hub-hide .6; m1=$(gpu)
for _ in 1 2 3 4 5; do say agent hub .5; say agent hub-hide .4; say agent quick .5; say agent quick-hide .4; done; m2=$(gpu)
expect "reopening holds on to nothing more ($m1, then $m2 KiB)" $((m2 <= m1 + 2048)) # the driver hands out and takes back 2 MiB at a time
echo "        KiB: $m0 before the first panel, hub open$open, hidden $m2"
say agent quit .5; saw agent "exit 0" "clean exit"
