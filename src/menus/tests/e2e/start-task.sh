# The agent's work in the start menu: a row of its own while it lasts
echo "The start menu while the agent works"
/usr/bin/python3 - 2> $O/agentd.log <<'P' &
import json, os, socket, time
s = socket.socket(socket.AF_UNIX); s.bind(os.environ["XDG_RUNTIME_DIR"] + "/os-agentd.sock"); s.listen(4)
task = {"id": "t1", "prompt": "메뉴 다섯 개의 대비를 다시 재고 표로 정리해 줘", "status": "running", "currentTool": "", "createdAt": int(time.time() * 1000)}
kept = []
s.settimeout(.2)
sent = False
while True:
    try: c, _ = s.accept(); c.sendall((json.dumps({"event": "snapshot", "tasks": [task], "runningCount": 1, "config": {}}) + "\n").encode()); kept.append(c)
    except TimeoutError: pass
    if not sent and os.path.exists("/tmp/fake/done"):
        sent = True
        for c in kept: c.sendall((json.dumps({"event": "task_update", "task": {**task, "status": "done", "finishedAt": int(time.time() * 1000)}, "runningCount": 0}) + "\n").encode())
P
sleep .4; . /tmp/e2e/common.sh
say d "open start"; up start; shot task-$THEME 0; cards 1 "still one card"
typed start fi; shot task-search 0; inject hold 14 20 hold 14 20; sleep .5
inject move $((START_X + 200)) $((FLOOR - 143)) click; saw d "action openAgentHub \\[t1\\]" "a click opens it in the hub"; hidden start
touch /tmp/fake/done; sleep .5; say d "open start"; up start; shot task-done 0; sleep 11; still start "with what is done" 2
bye
