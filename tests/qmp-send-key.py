#!/usr/bin/env python3
"""Send QMP send-key commands to a running QEMU."""
import json
import socket
import sys
import time

path = sys.argv[1]
keys = sys.argv[2:]

deadline = time.monotonic() + 30
connection = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)

while True:
    try:
        connection.connect(path)
        break
    except OSError:
        if time.monotonic() >= deadline:
            raise
        time.sleep(0.05)

connection.settimeout(5)
connection.recv(4096)


def command(payload):
    connection.sendall((json.dumps(payload) + "\r\n").encode())
    response = b""
    while b"\r\n" not in response:
        part = connection.recv(4096)
        if not part:
            break
        response += part
    return response


command({"execute": "qmp_capabilities"})

for key in keys:
    response = command({
        "execute": "send-key",
        "arguments": {"keys": [{"type": "qcode", "data": key}]},
    })
    if b'"error"' in response:
        raise SystemExit("send-key failed: %r" % response)

connection.close()
