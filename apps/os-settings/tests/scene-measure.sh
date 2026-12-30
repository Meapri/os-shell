. /tmp/tests/helpers.sh; echo "os-settings: launch, memory, rest"
launch() { # NAME   from exec to the first present
    local t0=$(date +%s%N); start "$1" os-settings --stats
    TRIES=100 until_ 'grep -q "^presented" $O/'"$1"'.log' || bad "$1 appears" "$(tail -2 $O/$1.log)"; sleep .4
    local log=$O/$1.log at; at() { echo $(( ($(sed -n "s/^$1 //p" "$log") - t0 / 1000) / 1000 )); }
    echo "        $1: first frame presented $(at presented) ms after exec (window built at $(at ready) ms)"
}
# The next one must not find the last one on its way out, however busy the machine is
leave() { local v=pid_$1; say "$1" quit; TRIES=100 until_ '! kill -0 '"${!v}"' 2>/dev/null'; }
launch cold; leave cold
for n in 1 2 3 4 5; do launch warm$n; leave warm$n; done
away; launch probe; sleep 1.5
awk '/^VmRSS|^RssAnon|^RssFile/ {printf "        %s %.1f MiB\n", $1, $2 / 1024}' /proc/$pid_probe/status
awk '/^Pss:/ {printf "        Pss: %.1f MiB\n", $2 / 1024}' /proc/$pid_probe/smaps_rollup
cat /proc/$pid_probe/fdinfo/* 2>/dev/null | awk '/^drm-client-id/ {id = $2} /^drm-resident/ && !seen[id, $1]++ {n += $2} END {printf "        GPU memory %.1f MiB\n", n / 1024}'
still() { # LABEL
    local a b; a=$(stat probe presents); rest probe "$1" 3; b=$(stat probe presents)
    expect "$1: no frames in 3 s ($a, then $b)" "$a == $b && $a > 0"
}
still "idle after launch"
for s in network sound input windows agent power bluetooth trackpad lumen about; do printf 'show %s\n' $s | python3 -c '
import socket, sys, os
s = socket.socket(socket.AF_UNIX); s.connect(os.environ["XDG_RUNTIME_DIR"] + "/os-settings.sock"); s.sendall(sys.stdin.buffer.read()); s.recv(99)'; sleep .6; done
sleep 2; still "idle after visiting every section"
awk '/^Pss:/ {printf "        Pss after visiting every section: %.1f MiB\n", $2 / 1024}' /proc/$pid_probe/smaps_rollup
quit; yes_ "nothing is left when closed" '! running && ! pgrep -x os-settings && ! pgrep -f "hanul-ctl watch" && [ ! -e $XDG_RUNTIME_DIR/os-settings.sock ]'
never probe "failed|rror" "without errors"
