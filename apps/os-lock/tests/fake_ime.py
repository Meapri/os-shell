#!/usr/bin/env python3
"""hanul-ime's socket: tells everybody who watches that it writes Hangul."""
import os
import socket

server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
server.bind(os.environ["XDG_RUNTIME_DIR"] + "/hanul-ime.sock")
server.listen()
watching = []
while True:
    client, _ = server.accept()
    client.recv(64)
    client.sendall(b'{"mode":"hangul","active":false,"composing":false}\n')
    watching.append(client)
