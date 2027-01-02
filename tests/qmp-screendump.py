#!/usr/bin/env python3
"""Capture a QEMU screendump over QMP and optionally verify its pixels."""
import json
import socket
import sys
import time


def connect(path):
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
    connection.sendall((json.dumps({"execute": "qmp_capabilities"}) + "\r\n").encode())
    response = b""

    while b"\r\n" not in response:
        part = connection.recv(4096)
        if not part:
            break
        response += part

    if b'"error"' in response:
        raise SystemExit("QMP capabilities failed: %r" % response)

    return connection


def command(connection, payload):
    connection.sendall((json.dumps(payload) + "\r\n").encode())
    response = b""

    while b"\r\n" not in response:
        part = connection.recv(4096)
        if not part:
            break
        response += part

    if b'"error"' in response:
        raise SystemExit("QMP command failed: %r" % response)


def read_ppm(path):
    data = open(path, "rb").read()

    if not data.startswith(b"P6"):
        raise SystemExit("screenshot is not a binary PPM: %s" % path)

    tokens = []
    index = 2

    while len(tokens) < 3:
        while index < len(data) and data[index] in b" \t\r\n":
            index += 1
        if index < len(data) and data[index:index + 1] == b"#":
            while index < len(data) and data[index] not in b"\r\n":
                index += 1
            continue
        start = index
        while index < len(data) and data[index] not in b" \t\r\n":
            index += 1
        if start == index:
            raise SystemExit("truncated PPM header: %s" % path)
        tokens.append(data[start:index])

    width = int(tokens[0])
    height = int(tokens[1])
    maximum = int(tokens[2])

    if maximum != 255:
        raise SystemExit("unsupported PPM maximum %d" % maximum)

    while index < len(data) and data[index] in b" \t\r\n":
        index += 1

    pixels = data[index:]
    needed = width * height * 3
    if len(pixels) < needed:
        raise SystemExit("truncated PPM pixels: %s" % path)

    return width, height, pixels


def verify_vkcube(width, height, pixels):
    if width != 640 or height != 480:
        raise SystemExit("vkcube screenshot size is %ux%u, wanted 640x480" %
                         (width, height))

    background = 0
    window = 0
    teal = 0

    for offset in range(0, width * height * 3, 3):
        red, green, blue = pixels[offset:offset + 3]
        if (red, green, blue) == (32, 32, 32):
            background += 1
        elif (red, green, blue) == (51, 51, 51):
            window += 1
        if green > red + 20 and blue > red + 10:
            teal += 1

    if background < 8000:
        raise SystemExit("vkcube screenshot has too little desktop background: %d" %
                         background)
    if window < 60000:
        raise SystemExit("vkcube screenshot has too little window background: %d" %
                         window)
    if teal < 4000:
        raise SystemExit("vkcube screenshot lacks rendered cube pixels: %d" % teal)

    print("screenshot: vkcube pixels verified (background=%d window=%d teal=%d)" %
          (background, window, teal))


def verify_triangle(width, height, pixels):
    if width != 640 or height != 480:
        raise SystemExit("direct screenshot size is %ux%u, wanted 640x480" %
                         (width, height))

    def pixel(x, y):
        offset = (y * width + x) * 3
        return pixels[offset:offset + 3]

    center = pixel(width // 2, height // 2)
    corner = pixel(0, 0)

    if not (center[1] > 200 and center[0] < 40 and center[2] < 40):
        raise SystemExit("direct screenshot center is not green: %r" % (center,))
    if not (corner[0] < 16 and corner[1] < 16 and corner[2] < 16):
        raise SystemExit("direct screenshot corner is not black: %r" % (corner,))

    print("screenshot: direct scanout pixels verified (center=%r corner=%r)" %
          (bytes(center), bytes(corner)))


path = sys.argv[1]
output = sys.argv[2]
check = sys.argv[3] if len(sys.argv) > 3 else None
connection = connect(path)
command(connection, {"execute": "screendump", "arguments": {"filename": output}})
connection.close()

if check == "vkcube":
    verify_vkcube(*read_ppm(output))
elif check == "triangle":
    verify_triangle(*read_ppm(output))
elif check:
    raise SystemExit("unknown screenshot check: %s" % check)
