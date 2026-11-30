"""Raptor's GLB archives (GLBAPI.C of the GPL 1.2 source): a 28-byte KEYFILE header (opt, offset, filesize,
name[16]) then one per item, each encrypted with the key "32768GLB" from SEED 0x19; an item with opt 1 is encrypted too."""
import struct, sys
KEY = b"32768GLB"; SEED = 0x19

def decrypt(buf):
    k = SEED % len(KEY); prev = KEY[k]; out = bytearray(len(buf))
    for i, b in enumerate(buf):
        out[i] = (b - KEY[k] - prev) & 0xFF
        prev = b
        k = (k + 1) % len(KEY)
    return bytes(out)

def items(path):
    data = open(path, 'rb').read()
    head = decrypt(data[:28]); n = struct.unpack('<I', head[4:8])[0]
    res = []
    for i in range(n):
        e = decrypt(data[28 * (i + 1):28 * (i + 2)])
        opt, off, size = struct.unpack('<III', e[:12]); name = e[12:28].split(b'\0')[0].decode('latin1')
        body = data[off:off + size]
        res.append((name, decrypt(body) if opt == 1 else body))
    return res

def sprite(pic):
    """GFX_PIC: type, opt, width, height(, ...) then segments {x, y, offset, length} + pixels, offset -1 ends."""
    w, h = struct.unpack('<II', pic[8:16]) if len(pic) >= 16 else (0, 0)
    p = 0x14; segs = []
    while p + 16 <= len(pic):
        x, y, off, ln = struct.unpack('<iiii', pic[p:p + 16])
        if off == -1: break
        p += 16; segs.append((x, y, pic[p:p + ln])); p += ln
    return segs

if __name__ == '__main__':
    for i, (n, b) in enumerate(items(sys.argv[1])):
        print(i, n, len(b))
