echo "What one process costs"
agentd; line() { echo "        $1"; }
RUN=-cold shell; line "cold start (no shader cache): wallpaper and bar on screen after $STARTED_MS ms"; RUN=-cold gone quit "cold"
for i in 1 2 3; do RUN=-warm$i shell; warm="${warm:-} $STARTED_MS"; [ $i = 3 ] || RUN=-warm$i gone TERM "warm $i" > /dev/null; done
line "warm starts:$warm ms"; RUN=-warm3; settle; sleep 1
line "at rest, only wallpaper and bar: $(memory); GPU $(( $(gpu) / 1024 )) MiB"
rest "wallpaper and bar, an empty desktop" 5
window work "작업 창"; put work 200 120 700 420; rest "with a floating window in focus" 5
line "threads $(ls /proc/$SHELL_PID/task | wc -l), descriptors $(ls /proc/$SHELL_PID/fd | wc -l), helpers: $(helpers)"
for round in 1 2; do
    for command in toggleStartMenu toggleAppDrawer toggleControlCenter toggleLauncher toggleQuickAgent toggleAgentHub toggleSessionMenu "openOverview all" "openSpatialRing 640 400"; do
        do_ $command; sleep .5; line "$round $command: $(memory | cut -d, -f1,2); GPU $(( $(gpu) / 1024 )) MiB"
        inject type '<Esc>'; sleep .3
    done
    settle; line "$round all closed again: $(memory); GPU $(( $(gpu) / 1024 )) MiB"
done
rest "after everything was open once" 5
s=$((10#$(date +%S))); sleep $((s < 58 ? 58 - s : 0)); f=$(st .frames) k=$(switches); sleep 4
line "the minute's tick: $(( $(switches) - k )) context switches, $(( $(st .frames) - f )) frames"
clean
