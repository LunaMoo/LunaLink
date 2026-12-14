#!/usr/bin/env python3
"""Wrap a Glyphix project built with `gx build` into a .app the watch installs (LunaLink: Watch > Apps on the
watch > Install an app from a file).

    npm i -g glyphix-cli         # the official toolchain (gx), MIT
    cd watch-apps/hello && gx build -d generic-watch-466x466
    python3 tools/make-app.py watch-apps/hello generic-watch-466x466

Needs Pillow for the icon. Format: see docs/s5-protocol.md, "Mini app packages".
"""
import json, os, struct, sys
from PIL import Image


def crc16(b):  # CRC-16/MODBUS
    c = 0xFFFF
    for x in b:
        c ^= x
        for _ in range(8):
            c = (c >> 1) ^ 0xA001 if c & 1 else c >> 1
    return c


def pack_app(package, files):
    names = b''; ents = []; blob = b''; n = len(files)
    for name, d in files:
        ents.append((len(names), len(d), crc16(d), 16 * (n - 1) + len(blob)))
        names += ('/' + package + '/' + name).encode() + b'\0'
        blob += d
    body = names + b''.join(struct.pack('<IIII', *e) for e in ents) + blob
    return struct.pack('<IHHHHII', 0xA1B2C8D9, 0x20, 0x0C, n, crc16(body), len(body), len(names)) + bytes(12) + body


def icon_bin(png, size=108):
    """RAW picture: big-endian RGB565, then 4-bit alpha, two pixels a byte (as the store's icons)."""
    im = Image.open(png).convert('RGBA').resize((size, size), Image.LANCZOS)
    px = im.load(); rgb = bytearray(); alpha = bytearray()
    for y in range(size):
        for x in range(size):
            r, g, b, a = px[x, y]
            v = (r >> 3) << 11 | (g >> 2) << 5 | b >> 3
            rgb += bytes((v >> 8, v & 255))
        for x in range(0, size, 2):
            alpha.append((px[x, y][3] & 0xF0) | (px[x + 1, y][3] >> 4))
    head = b'RAW\0' + struct.pack('<HHBBHI', size, size, 0x85, 0x66, 0, size * size * 2)
    return head + rgb + alpha


def main():
    project, device = sys.argv[1], sys.argv[2]
    src = json.load(open(os.path.join(project, 'src', 'manifest.json')))
    package = src['package']
    dist = os.path.join(project, '.glyphix-work', 'dist', device, package)
    files = [('bundle.pkg', open(os.path.join(dist, 'bundle.pkg'), 'rb').read())]
    if src.get('icon'):
        files.append(('icon.bin', icon_bin(os.path.join(project, 'src', src['icon'].lstrip('/')))))
    files.append(('manifest.json', open(os.path.join(dist, 'manifest.json'), 'rb').read()))
    out = sys.argv[3] if len(sys.argv) > 3 else package + '.app'
    open(out, 'wb').write(pack_app(package, files))
    print('wrote', out)


if __name__ == '__main__':
    main()
