#!/usr/bin/env python3
"""lumen-id without a camera: the same lines at the same pace, with a drawn face that follows the instructions.

/tmp/fake/lumen.pace   seconds per step (default 0.7)
/tmp/fake/lumen.hold   stops at this step and goes on looking until it is told to end
/tmp/fake/lumen.end    how it ends instead: timeout, not_recognized, silent
"""
import base64, json, math, os, select, signal, sys, time

FAKE = "/tmp/fake"
PROFILES = f"{FAKE}/lumen.profiles"
SIDE = 96
PROMPTS = ["카메라 정면을 바라봐 주세요", "고개를 천천히 왼쪽으로 돌려보세요", "이번에는 오른쪽으로 돌려보세요",
           "턱을 살짝 들어 보세요", "다시 정면을 바라봐 주세요", "얼굴 데이터를 저장하는 중…"]
POSES = [(0, 0), (0.5, 0), (-0.5, 0), (0, -0.3), (0, 0), (0, 0)]


def setting(name, default):
    try:
        return open(f"{FAKE}/lumen.{name}").read().strip() or default
    except OSError:
        return default


def log(text):
    with open(f"{FAKE}/calls", "a") as calls:
        calls.write(text + "\n")


def tell(**event):
    print(json.dumps(event, ensure_ascii=False), flush=True)


def profiles():
    try:
        return json.load(open(PROFILES))
    except OSError:
        return []


def face(cx, cy, size, yaw, pitch):
    """A head lit by a lamp at the camera, as infrared shows it."""
    def spot(x, y, sx, sy):
        return math.exp(-(x * x / (2 * sx * sx) + y * y / (2 * sy * sy)))
    def edge(inside, width):  # 0 outside, 1 inside, soft between
        t = max(0.0, min(1.0, inside / width + 0.5))
        return t * t * (3 - 2 * t)

    def mix(under, over, cover):
        return under + (over - under) * cover
    out = bytearray()
    rx, ry = size * 0.39, size * 0.53
    soft = 1.6 / (rx * SIDE)
    for py in range(SIDE):
        for px in range(SIDE):
            x, y = ((px + .5) / SIDE - cx) / rx, ((py + .5) / SIDE - cy) / ry
            value = 0.035
            sx, sy = x / 2.2, (y - 2.0) / 0.85  # shoulders
            r = math.hypot(sx, sy)
            value = mix(value, 0.08 + 0.20 * math.sqrt(max(0, 1 - r * r)), edge(1 - r, soft))
            if 0.4 < y < 1.6:  # neck
                n = abs(x + yaw * .12) / .50
                value = mix(value, 0.10 + 0.26 * math.sqrt(max(0, 1 - n * n)), edge(1 - n, soft * 2) * edge(1.5 - y, .3))
            for side in (-1, 1):  # ears
                r = math.hypot((x - side * .98 + yaw * .22) / .12, (y - .02) / .20)
                value = mix(value, 0.30, edge(1 - r, soft * 8) * (1 if side * yaw <= .05 else .2))
            r = math.hypot(x / 1.07, (y + 0.13) / 1.03)
            if y < 0.05:  # hair
                value = mix(value, 0.10 + 0.10 * max(0, 1 - r) + 0.05 * spot(x + .3, y + .95, .35, .12), edge(1 - r, soft) * edge(.05 - y, .3))
            jaw = 1 - .16 * max(0, y) ** 2
            r = math.hypot(x / jaw, y)
            cover = edge(1 - r, soft)
            if cover > 0:
                z = math.sqrt(max(0, 1 - r * r))
                u, v = x - yaw * .62 * z, y - pitch * .62 * z
                skin = 0.20 + 0.56 * z ** 0.75
                for side in (-1, 1):
                    skin -= 0.20 * spot(u + side * .36, v + .15, .17, .09)     # sockets
                    skin -= 0.30 * spot(u + side * .36, v + .13, .085, .045)   # eyes
                    skin += 0.30 * spot(u + side * .36 - .015, v + .14, .018, .016)  # the lamp in them
                    skin -= 0.22 * spot(u + side * .37, v + .31, .15, .028)    # brows
                    skin -= 0.12 * spot(u + side * .075, v - .30, .035, .025)  # nostrils
                    skin -= 0.07 * spot(u + side * .30, v - .40, .06, .16)     # cheeks
                skin += 0.13 * spot(u, v - .10, .055, .20) + 0.07 * spot(u, v - .24, .09, .06)
                skin -= 0.20 * spot(u, v - .545, .17, .022) + 0.06 * spot(u, v - .62, .12, .03)
                skin += 0.10 * spot(u, v + .50, .30, .12) + 0.05 * spot(u, v - .78, .12, .07)
                line = -0.62 + 0.26 * u * u + pitch * .1
                skin = mix(skin, 0.13, edge(line - v, .10))
                value = mix(value, skin, cover)
            out.append(int(max(0, min(1, value)) * 255))
    return bytes(out)


def hung_up():
    log("lumen-id camera off: hung up")
    os._exit(1)


def look(step, total, pose, now, settle):
    yaw, pitch = pose
    cx, cy, size = 0.5 + 0.012 * math.sin(now * 1.3) + yaw * .05, 0.49 + 0.008 * math.sin(now * 1.9) + pitch * .05, 0.62
    tell(event="frame", detected=True, score=0.91, cx=round(cx, 3), cy=round(cy, 3), size=size, step=step, total=total,
         state="settle" if settle else "turn", message=PROMPTS[step] if total else "", previewSide=SIDE,
         preview=base64.b64encode(face(cx, cy, size, yaw, pitch)).decode())


def scan(enroll):
    total = 5 if enroll else 0
    pace, hold, end = float(setting("pace", 0.7)), int(setting("hold", -1)), setting("end", "")
    enroll and tell(event="progress", step=0, total=5, message=PROMPTS[0]) or enroll or tell(event="scanning")
    begin = changed = time.monotonic()
    step, pose = 0, [0.0, 0.0]
    while True:
        now = time.monotonic()
        for axis in (0, 1):
            pose[axis] += (POSES[step][axis] - pose[axis]) * 0.45
        if end and now - begin > 1.2:
            if end == "silent":
                sys.exit("lumen-id: 연결이 끊어졌어요")
            return tell(event="error", reason="timeout", detail="no_face") if enroll else tell(event=end, bestScore=0.21)
        if now - changed > pace and step != hold:
            step, changed = step + 1, now
            if not enroll and step == 2:
                return tell(event="matched", score=0.83, elapsedMs=412)
            if enroll:
                tell(event="progress", step=step, total=5, message=PROMPTS[step])
                if step == 5:
                    label = sys.argv[sys.argv.index("--label") + 1]
                    new = {"id": f"face-{len(profiles()) + 1}", "label": label, "createdAt": 1798600000, "samples": 5}
                    json.dump(profiles() + [new], open(PROFILES, "w"))
                    return tell(event="enrolled", id=new["id"], label=label, samples=5)
        look(step if enroll else 0, total, pose, now, now - changed < 0.3)
        # As the real one: ends as soon as nobody reads
        poll = select.poll()
        poll.register(1, 0)
        if poll.poll(90):
            hung_up()


command = sys.argv[1]
if command == "status":
    tell(ok=True, enabled=setting("enabled", "1") == "1", cameraAvailable=True, cameraDevice="/dev/video2",
         cameraName="HP FHD Camera: HP IR Camera", modelsReady=True, enrolledCount=len(profiles()), threshold=0.42,
         profiles=profiles())
    sys.exit()
log("lumen-id " + " ".join(sys.argv[1:]))
if command in ("enable", "disable"):
    open(f"{FAKE}/lumen.enabled", "w").write("1" if command == "enable" else "0")
    tell(ok=True, enabled=command == "enable")
elif command == "delete":
    gone = sys.argv[sys.argv.index("--id") + 1] if "--id" in sys.argv else None
    json.dump([p for p in profiles() if gone and p["id"] != gone], open(PROFILES, "w"))
    tell(ok=True)
else:
    # The settings may not signal a process of root, so this one does not listen to signals either
    signal.signal(signal.SIGTERM, signal.SIG_IGN)
    try:
        scan(command == "enroll")
    except BrokenPipeError:  # hung up while it was drawing
        hung_up()
