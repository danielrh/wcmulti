# p2text.py: the game's texts.  A TEXT chunk: the tree's offset, the strings' count, then for each string its byte
# offset and the bits already used of that byte; at the tree: a dword, the nodes' top + 1 (node numbers from 256),
# the root, then for each node its child for a 1 bit and its child for a 0 bit (under 256: a character; 255 ends the
# string).  Bits from each byte's top (0x51332).
import struct, os, sys, zlib
def texts(b):
    hs, n = struct.unpack('<II', b[:8]); ents = [struct.unpack('<II', b[8+8*k:16+8*k]) for k in range(n)]
    _, top, root = struct.unpack('<3I', b[hs:hs+12]); cnt = top - 256
    nodes = struct.unpack('<%dI' % (2 * cnt), b[hs+12:hs+12+8*cnt]); out = []
    for off, bit in ents:
        s = bytearray(); node = root
        while off + bit // 8 < len(b) and len(s) < 6000:
            if node > 255:
                v = (b[off + bit // 8] >> (7 - bit % 8)) & 1; bit += 1
                node = nodes[2 * (node - 256) + (0 if v else 1)]
            else:
                if node == 255: break
                s.append(node); node = root
        out.append(s.decode('latin1'))
    return out
def chunk_texts(path, tag=b'TEXT'):
    d = open(path, 'rb').read(); i = d.find(tag); sz = struct.unpack('>I', d[i+4:i+8])[0]; b = d[i+8:i+8+sz]
    if b[:4] == b'Def!': b = zlib.decompress(b[12:])
    return texts(b)
if __name__ == '__main__':
    t = chunk_texts(sys.argv[1], sys.argv[2].encode() if len(sys.argv) > 2 else b'TEXT')
    for i, s in enumerate(t): print(i, repr(s))
