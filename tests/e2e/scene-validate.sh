echo "Vulkan validation, and every way to end it"
if [ -d /tmp/layers ]; then V=--validate; else V=; echo "        no validation layer (VK_LAYERS): without it"; fi
agentd; RUN=-1; shell $V; window work "작업 창"; ticker build "빌드 로그"; to_space build 91; tray dropbox Dropbox
is "a second shell is refused" "$(~/.local/bin/os-shell 2>&1; echo $?)" "os-shell: no control socket: another shell already listens at $XDG_RUNTIME_DIR/os-shell.sock
1"
for command in toggleStartMenu toggleAppDrawer toggleLauncher toggleControlCenter toggleQuickAgent toggleAgentHub toggleSessionMenu "openOverview all" "openSpatialRing 640 400" volumeUp "setSnapPreview left"; do do_ $command; sleep .7; done
notify-send 알림 내용; theme dark .8; theme light .8; do_ setSnapPreview none; do_ parkActiveToBubble; sleep .8; is "a bubble" "$(st .surfaces.bubbles.mapped)" true; do_ popLastBubble; sleep .5
for i in 1 2 3; do for command in toggleStartMenu toggleControlCenter toggleAgentHub "openOverview all"; do do_ $command; sleep .12; done; done
valid() { [ -z "$V" ] || is "$1: validation" "$(grep -E 'validation issues' $O/shell$RUN.log)" "os-shell: 0 Vulkan validation issues"; }
gone quit "quit with the overview open"; valid quit; EXPECTED='validation issues' clean
RUN=-2; shell $V; do_ toggleAgentHub; notify-send 알림 내용; do_ volumeUp; sleep .8; gone TERM "SIGTERM with the hub, a toast and the OSD"; valid SIGTERM; EXPECTED='validation issues' clean
RUN=-3; shell $V; do_ toggleControlCenter; sleep .06; gone INT "SIGINT in the middle of a fade"; valid SIGINT; EXPECTED='validation issues' clean
RUN=-4; shell; kill -9 $SHELL_PID; wait $SHELL_PID 2> /dev/null; expect "a killed shell leaves its socket" $(( $([ -S $XDG_RUNTIME_DIR/os-shell.sock ]; echo $?) == 0 ))
pkill -f 'fake/events|hanul-ctl watch'; RUN=-5; shell && ok "and the next one takes its place"; clean
RUN=-6; gone TERM "that one" ; RUN=-7; shell --readonly-bus; is "--readonly-bus owns no name" "$(st '[.notificationServer, .trayWatcher] | map(tostring) | join(" ")')" "false false"
