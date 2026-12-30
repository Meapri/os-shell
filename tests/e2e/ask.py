"""ask.py PROMPT   submits a task to os-agentd, as a client other than the shell."""
import json
import os
import socket
import sys

with socket.socket(socket.AF_UNIX) as connection:
    connection.settimeout(5)
    connection.connect(os.environ["XDG_RUNTIME_DIR"] + "/os-agentd.sock")
    connection.sendall(json.dumps({"op": "submit", "prompt": sys.argv[1], "reqId": 1}).encode() + b"\n")
    reply = b""
    while not reply.endswith(b"\n"):
        reply += connection.recv(4096) or b"\n"
    sys.exit(0 if json.loads(reply).get("ok") else reply.decode())
