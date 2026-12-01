"""A machine's recording (WCLAB=<dir>: <dir>/rec.bin, src/cpu/wcnet_lab.h): its pictures by emulated time, its events
(the wall clock every 200 ms, the other pilots' markers), and two machines' moments paired by the wall clock.

  'V' a picture: width, height (16 bits each), bpp, then the palette (768: r, g, b) and the pixels; 'S' the same again;
  'E' an event (JSON); each chunk: its type, its length (32 bits), the emulated ms (a double), the payload.
"""
import bisect, json, mmap, os, struct
import numpy as np
from PIL import Image


class Take:
    def __init__(self, d):
        f = open(os.path.join(d, 'rec.bin'), 'rb')
        self.m = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
        assert self.m[:7] == b'WCLAB1\n', d
        self.pics, self.events = [], []
        pos, last, size = 7, None, len(self.m)
        while pos + 13 <= size:
            kind = self.m[pos:pos + 1]
            n, ms = struct.unpack_from('<Id', self.m, pos + 1)
            p = pos + 13
            if p + n > size: break
            if kind == b'V':
                last = p; self.pics.append((ms, p, True))
            elif kind == b'S' and last is not None:
                self.pics.append((ms, last, False))
            elif kind == b'E':
                self.events.append((ms, json.loads(self.m[p:p + n].decode())))
            pos = p + n
        self.pic_ms = [ms for ms, _, _ in self.pics]
        w = [(ms, e['ms']) for ms, e in self.events if e.get('t') == 'wall']
        self.wall_e = np.array([a for a, _ in w], float); self.wall_w = np.array([b for _, b in w], float)
        mk = [(ms, e['m']) for ms, e in self.events if e.get('t') == 'tvmark']
        self.mark_ms = [ms for ms, _ in mk]; self.marks = [m for _, m in mk]
        self._cache = (None, None)

    def picture(self, ms):
        """the picture shown at emulated ms (RGB, as recorded: 640 x 480)"""
        k = max(0, bisect.bisect_right(self.pic_ms, ms) - 1)
        p = self.pics[k][1]
        if self._cache[0] == p: return self._cache[1]
        w, h, bpp = struct.unpack_from('<HHB', self.m, p)
        pal = np.frombuffer(self.m, np.uint8, 768, p + 5).reshape(256, 3)
        px = np.frombuffer(self.m, np.uint8, w * h, p + 5 + 768).reshape(h, w)
        im = Image.fromarray(pal[px], 'RGB')
        self._cache = (p, im)
        return im

    def new_picture(self, ms0, ms1):
        """the emulated times of new pictures in [ms0, ms1) (the game's frames, as the screen showed them)"""
        a, b = bisect.bisect_left(self.pic_ms, ms0), bisect.bisect_left(self.pic_ms, ms1)
        return [self.pics[k][0] for k in range(a, b) if self.pics[k][2]]

    def markers(self, ms):
        k = bisect.bisect_right(self.mark_ms, ms) - 1
        return self.marks[k] if k >= 0 and ms - self.mark_ms[k] < 250 else []

    def wall(self, ms): return float(np.interp(ms, self.wall_e, self.wall_w))
    def at_wall(self, wall): return float(np.interp(wall, self.wall_w, self.wall_e))
    def start_s(self): return self.pic_ms[0] / 1000 if self.pic_ms else 0


def paired(a, b, ms):
    """b's emulated ms at the wall-clock moment of a's ms"""
    return b.at_wall(a.wall(ms))
