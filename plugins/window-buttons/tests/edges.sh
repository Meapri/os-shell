# Sourced by the scenes of this directory, after the helpers of os-shell's end-to-end tests.
. /tmp/e2e/windows.sh
pixel() { grim -g "$1,$2 1x1" -t ppm - | tail -c 3 | od -An -tu1 | awk '{print $1}'; }
differs() { [ "$1" != "$2" ] && echo yes || echo "no, both $1"; }
lua() { hyprctl eval "$1" > /dev/null; }
term() { # CLASS [OPTION...]   a white terminal that writes down what it gets from the compositor
    local class=$1; shift
    DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent WAYLAND_DEBUG=1 kitty --config NONE --class $class -o background=#ffffff -o foreground=#18181b \
        -o remember_window_size=no -o initial_window_width=600 -o initial_window_height=300 -o update_check_interval=0 -o cursor_blink_interval=0 -o confirm_os_window_close=0 "$@" > $O/$class.log 2>&1 &
    opened $class
}
presses() { grep -oE 'button\([0-9]+, [0-9]+, 27[23], [01]\)' $O/$1.log | tail -n +$((${2:-0} + 1)) | sed -E 's/.*, 272, /left/; s/.*, 273, /right/; s/\)//; s/1$/ down/; s/0$/ up/' | xargs; } # CLASS [SKIPPED]
heard() { grep -cE 'button\([0-9]+, [0-9]+, 27[23], [01]\)' $O/$1.log; }
away() { inject move 1270 700 move 1271 701; }
