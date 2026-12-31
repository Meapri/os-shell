#!/usr/bin/env bash
# greeter-session.sh [OS_LOCK] [OUTDIR] [SCREENSHOT_DIR]
#
# Full sandboxed E2E verification of os-lock --greeter in a private headless Hyprland
# using the REAL greeter/hyprland.conf, REAL greeter/os-greeter-run, and a real mock GREETD_SOCK server.
# Never touches the live desktop, /etc, /usr/local, or greetd.
set -euo pipefail

here=$(dirname "$(realpath "$0")")
tests_dir=$(realpath "$here/..")
greeter_dir=$(realpath "$here/../../greeter")
lock=$(realpath "${1:-$here/../../build/os-lock}")
out=$(realpath -m "${2:-/tmp/os-greeter-e2e}")
shot_dir=$(realpath -m "${3:-$out}")

uiui=${OS_SHELL_UIUI_SRC:-$HOME/Projects/uiui-linux}
tools=${UIUI_TEST_TOOLS:-$uiui/.build-linux/Platform/Linux/tests}

rm -rf "$out"
mkdir -p "$out/light" "$out/dark" "$shot_dir"

run_phase() {
    local phase=$1 theme=$2 wait_monitor=$3
    local dir="$out/$phase"
    mkdir -p "$dir/sys/power_supply/BAT0" "$dir/sys/leds/input0::capslock" "$dir/cache"
    echo 0 > "$dir/sys/leds/input0::capslock/brightness"
    for pair in type=Battery present=1 capacity=78 status=Discharging; do
        echo "${pair#*=}" > "$dir/sys/power_supply/BAT0/${pair%%=*}"
    done
    printf '%s\n' "$theme" > "$dir/theme"

    # Mock greetd UNIX socket server (writes JSONL trace to /tmp/out/greetd-events.jsonl)
    cat > "$dir/mock_greetd.py" <<'PY'
#!/usr/bin/env python3
import json, os, socket, struct, sys

sock_path = sys.argv[1]
log_path = sys.argv[2]
expected_user = sys.argv[3]
expected_pw = sys.argv[4]

if os.path.exists(sock_path):
    os.unlink(sock_path)

srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
srv.bind(sock_path)
os.chmod(sock_path, 0o600)
srv.listen(8)

def log_event(obj):
    with open(log_path, "a", encoding="utf-8") as f:
        f.write(json.dumps(obj, ensure_ascii=False) + "\n")
        f.flush()

def recv_exact(conn, n):
    buf = bytearray()
    while len(buf) < n:
        chunk = conn.recv(n - len(buf))
        if not chunk:
            return None
        buf.extend(chunk)
    return bytes(buf)

def recv_msg(conn):
    hdr = recv_exact(conn, 4)
    if not hdr:
        return None
    (length,) = struct.unpack("=I", hdr)
    body = recv_exact(conn, length)
    if body is None:
        return None
    return json.loads(body.decode("utf-8"))

def send_msg(conn, obj):
    raw = json.dumps(obj, ensure_ascii=False).encode("utf-8")
    conn.sendall(struct.pack("=I", len(raw)) + raw)

log_event({"event": "ready"})

while True:
    conn, _ = srv.accept()
    with conn:
        conn.settimeout(5.0)
        try:
            req = recv_msg(conn)
            if not req:
                continue
            log_event({"req": req})
            if req.get("type") != "create_session":
                send_msg(conn, {"type": "error", "error_type": "error", "description": "expected create_session"})
                continue
            user = req.get("username", "")
            send_msg(conn, {"type": "auth_message", "auth_message_type": "secret", "auth_message": "Password:"})
            resp = recv_msg(conn)
            if not resp:
                continue
            log_event({"req": resp})
            if user == expected_user and resp.get("response") == expected_pw:
                send_msg(conn, {"type": "success"})
                start_req = recv_msg(conn)
                if start_req:
                    log_event({"req": start_req})
                    if start_req.get("type") == "start_session":
                        send_msg(conn, {"type": "success"})
                    else:
                        send_msg(conn, {"type": "error", "error_type": "error", "description": "expected start_session"})
            else:
                send_msg(conn, {"type": "error", "error_type": "auth_error", "description": "비밀번호가 올바르지 않습니다"})
                cancel_req = recv_msg(conn)
                if cancel_req:
                    log_event({"req": cancel_req})
                    send_msg(conn, {"type": "success"})
        except Exception as e:
            log_event({"server_error": str(e)})
PY
    chmod +x "$dir/mock_greetd.py"

    # Thin shim passed via OS_GREETER_BIN so REAL greeter/hyprland.conf + REAL greeter/os-greeter-run run unmodified,
    # while exposing --stats on /tmp/probe.in and /tmp/out/probe.log for automated assertions.
    cat > "$dir/greeter-shim.sh" <<SHIM
#!/usr/bin/env sh
if [ "${wait_monitor}" = "1" ]; then
    for _ in \$(seq 100); do
        if hyprctl monitors 2>/dev/null | grep -q '1920x1200'; then
            break
        fi
        sleep 0.05
    done
fi
exec /tmp/os-lock "\$@" --stats < /tmp/probe.in > /tmp/out/probe.log 2>&1
SHIM
    chmod +x "$dir/greeter-shim.sh"

    local fonts=()
    [ -d "$HOME/.config/fontconfig" ] && fonts=(--ro-bind "$HOME/.config/fontconfig" /home/greeter/.config/fontconfig)

    local inner
    inner=$(cat <<'INNER'
set -u
mkdir -p /tmp/fake /tmp/fakebin /home/greeter/.config
touch /tmp/fake/wifi
ln -s /tmp/tests/fake_nmcli.sh /tmp/fakebin/nmcli
export PATH="/tmp/fakebin:$PATH"

export GREETD_SOCK="/tmp/greetd.sock"
python3 /tmp/out/mock_greetd.py "$GREETD_SOCK" /tmp/out/greetd-events.jsonl naen opensesame > /tmp/out/mock_greetd.log 2>&1 &
GPID=$!
for _ in $(seq 50); do [ -S "$GREETD_SOCK" ] && break; sleep 0.05; done
[ -S "$GREETD_SOCK" ] || { echo "mock greetd did not start"; exit 1; }

mkfifo /tmp/probe.in
exec {fd_probe}<>/tmp/probe.in
: > /tmp/out/probe.log

export OS_GREETER_BIN="/tmp/out/greeter-shim.sh"
export OS_GREETER_THEME_FILE="/tmp/out/theme"

# Launch Hyprland with the REAL greeter/hyprland.conf (which runs REAL /usr/local/bin/os-greeter-run via hyprland.start)
LD_PRELOAD=/tmp/bin/headless_gpu.so Hyprland -c /tmp/greeter/hyprland.conf > /tmp/out/hyprland.log 2>&1 &
export HPID=$!

for _ in $(seq 100); do
    sock=$(find "$XDG_RUNTIME_DIR" -maxdepth 1 -name "wayland-*" -type s 2>/dev/null | head -1)
    [ -n "$sock" ] && break
    sleep 0.1
done
[ -n "$sock" ] || { echo "Hyprland did not start"; tail -30 /tmp/out/hyprland.log; exit 1; }
export WAYLAND_DISPLAY=$(basename "$sock")
export HYPRLAND_INSTANCE_SIGNATURE=$(ls "$XDG_RUNTIME_DIR/hypr" | head -1)

# Ensure a headless monitor exists and configure it deterministically to 1920x1200 @ 1.5x (1280x800 logical points)
for _ in $(seq 20); do
    hyprctl monitors | grep -q HEADLESS && break
    hyprctl output create headless > /dev/null
    sleep 0.2
done
mon=$(hyprctl monitors | awk '/^Monitor /{print $2; exit}')
hyprctl eval "hl.monitor({ output = \"${mon:-HEADLESS-1}\", mode = \"1920x1200@60\", position = \"0x0\", scale = 1.5 })" > /dev/null 2>&1 || true
for _ in $(seq 30); do
    hyprctl monitors | grep -q '1920x1200' && break
    sleep 0.1
done
sleep 0.3
hyprctl dismissnotify > /dev/null 2>&1 || true

. /tmp/lib.sh
. /tmp/tests/helpers.sh

# Locate the os-lock process launched by REAL os-greeter-run
pid_probe=""
for _ in $(seq 60); do
    pid_probe=$(pgrep -x os-lock | head -1 || true)
    [ -n "$pid_probe" ] && break
    sleep 0.1
done
[ -n "$pid_probe" ] || { echo "os-lock did not start via os-greeter-run"; cat /tmp/out/probe.log; tail -30 /tmp/out/hyprland.log; exit 1; }
ok "os-lock --greeter launched via real hyprland.conf + os-greeter-run (pid $pid_probe)"

yes_ "presents frame 1" '(( $(stat probe presents 2>/dev/null || echo 0) > 0 ))'

EXPECTED_DISPLAY=$(getent passwd naen | cut -d: -f5 | cut -d, -f1)
[ -n "$EXPECTED_DISPLAY" ] || EXPECTED_DISPLAY="naen"

if [ "$PHASE" = "light" ]; then
    says "light=1 .*media=0 .*user=\[${EXPECTED_DISPLAY}\]" "light mode, no media, user=${EXPECTED_DISPLAY}"
    sleep 1; away; settle_minute 45; shot greeter-light
    # Verify SIGTERM cleanly exits greeter AND os-greeter-run exits Hyprland
    kill -TERM "$pid_probe"
    yes_ "os-lock exits cleanly on SIGTERM" '! kill -0 $pid_probe 2>/dev/null'
    yes_ "os-greeter-run exits Hyprland cleanly" '! kill -0 $HPID 2>/dev/null'
    expect "zero leftover os-lock processes" "$(pgrep -xc os-lock || true) == 0"
    expect "zero leftover Hyprland processes" "$(pgrep -xc Hyprland || true) == 0"
else
    if grep -q '^greeter after' /tmp/out/probe.log; then
        echo "        $(grep '^greeter after' /tmp/out/probe.log)"
    fi
    says "light=0 .*checking=0 .*media=0 .*unlocked=0 .*failures=0 dots=0 .*user=\[${EXPECTED_DISPLAY}\]" \
        "dark mode, empty field, no media, user=${EXPECTED_DISPLAY}"
    sleep 1; away; settle_minute 45; shot greeter-dark
    echo "        memory: $(awk '/^Rss|^Pss:|^Private_Dirty/ {printf "%s %.1f MB  ", $1, $2 / 1024}' /proc/$pid_probe/smaps_rollup)"

    # 3s idle check: 0 frames, 0 wakeups, 0 CPU ticks
    still "greeter idle"

    # Wrong password: field shakes, error shown, cancel_session sent, greeter stays alive
    shakes "wrong password shakes the field"
    says 'checking=0 .*unlocked=0 .*failures=1 .*message=\[비밀번호가 올바르지 않습니다\]' "shows error after wrong password"
    yes_ "mock greetd received cancel_session" 'grep -q "\"cancel_session\"" /tmp/out/greetd-events.jsonl'
    expect "os-lock stays alive after wrong password" "$(kill -0 $pid_probe 2>/dev/null && echo 1 || echo 0) == 1"
    expect "greeter Hyprland stays alive" "$(kill -0 $HPID 2>/dev/null && echo 1 || echo 0) == 1"

    # Right password: create_session -> post_auth_message_response -> start_session -> os-lock exits 0 -> Hyprland exits
    inject type 'opensesame<Enter>'
    yes_ "os-lock reports unlocked" 'grep -q "^unlocked after" /tmp/out/probe.log'
    yes_ "os-lock exits cleanly after unlock fade" '! kill -0 $pid_probe 2>/dev/null'
    yes_ "os-greeter-run cleanly exits Hyprland" '! kill -0 $HPID 2>/dev/null'
    expect "zero leftover os-lock processes" "$(pgrep -xc os-lock || true) == 0"
    expect "zero leftover Hyprland processes" "$(pgrep -xc Hyprland || true) == 0"

    # Verify exact greetd IPC transcript
    python3 - /tmp/out/greetd-events.jsonl <<'CHECK_IPC'
import json, sys
events = [json.loads(line) for line in open(sys.argv[1], encoding="utf-8") if line.strip()]
reqs = [e["req"] for e in events if "req" in e]
types = [r.get("type") for r in reqs]
assert types == [
    "create_session",
    "post_auth_message_response",
    "cancel_session",
    "create_session",
    "post_auth_message_response",
    "start_session",
], f"unexpected greetd sequence: {types}"
assert reqs[0]["username"] == "naen", reqs[0]
assert reqs[1]["response"] == "nope", reqs[1]
assert reqs[3]["username"] == "naen", reqs[3]
assert reqs[4]["response"] == "opensesame", reqs[4]
assert reqs[5]["cmd"] in (
    ["/usr/local/bin/os-user-session"],
    ["uwsm", "start", "-e", "-D", "Hyprland", "hyprland.desktop"],
), reqs[5]
assert reqs[5]["env"] == [
    "XDG_SESSION_TYPE=wayland",
    "XDG_SESSION_DESKTOP=Hyprland",
    "XDG_CURRENT_DESKTOP=Hyprland",
], reqs[5]
CHECK_IPC
    expect "exact greetd IPC transcript (wrong+cancel, then right+start_session)" "$? == 0"

    from[probe]=0
    never probe "failed|rror|warning" "os-lock log has zero errors or warnings"
fi

kill "$GPID" 2>/dev/null || true
cp "$XDG_RUNTIME_DIR"/hypr/*/hyprland.log /tmp/out/ 2>/dev/null || true
echo "$pass passed, $fail failed"
exit $((fail > 0))
INNER
)

    timeout "${LIMIT:-90}" bwrap \
        --ro-bind / / \
        --dev /dev --dev-bind /dev/dri/renderD128 /dev/dri/renderD128 \
        --proc /proc \
        --tmpfs /run --tmpfs /tmp --tmpfs /home \
        --tmpfs /usr/local/bin \
        --dir /home/greeter --dir /home/greeter/.config "${fonts[@]}" \
        --bind "$dir" /tmp/out \
        --bind "$dir/cache" /tmp/cache \
        --bind "$dir/sys/power_supply" /sys/class/power_supply \
        --bind "$dir/sys/leds" /sys/class/leds \
        --ro-bind "$tests_dir" /tmp/tests \
        --ro-bind "$tools" /tmp/bin \
        --ro-bind "$uiui/Platform/Linux/tests/e2e/lib.sh" /tmp/lib.sh \
        --ro-bind "$greeter_dir" /tmp/greeter \
        --ro-bind "$greeter_dir/os-greeter-run" /usr/local/bin/os-greeter-run \
        --ro-bind "$lock" /tmp/os-lock \
        --unshare-pid --unshare-ipc --unshare-net --die-with-parent --new-session --clearenv \
        --setenv PATH /usr/bin \
        --setenv HOME /home/greeter \
        --setenv USER greeter \
        --setenv LANG C.UTF-8 \
        --setenv TZ Asia/Seoul \
        --setenv XDG_CACHE_HOME /tmp/cache \
        --setenv PHASE "$phase" \
        --perms 0700 --dir /run/user/greeter --setenv XDG_RUNTIME_DIR /run/user/greeter \
        --setenv HYPRLAND_NO_SD_VARS 1 --setenv HYPRLAND_NO_SD_NOTIFY 1 \
        --chdir /home/greeter \
        dbus-run-session -- bash -c "$inner" > "$dir/result.txt" 2>&1
}

code=0
echo "== greeter light"
run_phase light light 0 || code=1
grep -E '^ {2,}|passed|failed|did not start|AssertionError' "$out/light/result.txt" || tail -20 "$out/light/result.txt"

echo "== greeter dark"
run_phase dark dark 1 || code=1
grep -E '^ {2,}|passed|failed|did not start|AssertionError' "$out/dark/result.txt" || tail -20 "$out/dark/result.txt"

if [ -f "$out/light/greeter-light.png" ]; then
    cp -f "$out/light/greeter-light.png" "$shot_dir/greeter-light.png"
fi
if [ -f "$out/dark/greeter-dark.png" ]; then
    cp -f "$out/dark/greeter-dark.png" "$shot_dir/greeter-dark.png"
fi

exit "$code"
