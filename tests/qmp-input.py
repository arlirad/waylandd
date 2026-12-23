#!/usr/bin/env python3
"""Send key and mouse input to a running QEMU over QMP.

Commands are given as tokens:
  key:a        press and release qcode a
  move:20:10   relative mouse motion
  button:1     mouse button state (1 left pressed, 0 released)
"""
import json
import socket
import sys
import time

path = sys.argv[1]
commands = sys.argv[2:]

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
    if b'"error"' in response:
        raise SystemExit("QMP command failed: %r" % response)
    return response


command({"execute": "qmp_capabilities"})

for item in commands:
    kind, _, rest = item.partition(":")

    if kind == "key":
        command({
            "execute": "send-key",
            "arguments": {"keys": [{"type": "qcode", "data": rest}]},
        })
    elif kind == "move":
        x, y = rest.split(":")
        command({
            "execute": "human-monitor-command",
            "arguments": {"command-line": "mouse_move %s %s" % (x, y)},
        })
    elif kind == "button":
        command({
            "execute": "human-monitor-command",
            "arguments": {"command-line": "mouse_button %s" % rest},
        })
    elif kind == "sleep":
        time.sleep(float(rest))
    else:
        raise SystemExit("unknown input command: %s" % item)

connection.close()
