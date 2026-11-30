import sys
from PIL import Image, ImageDraw
sys.path.insert(0, sys.argv[1]); import glb
OUT = sys.argv[2]
it = glb.items(sys.argv[3])
pal = [min(255, (v & 63) * 4 + ((v & 63) >> 4)) for v in it[0][1]]
rgb = lambda c: tuple(pal[3 * c:3 * c + 3])

def tint_px(c, tint, x, y):   # the layer's tint_px (wcnet_rap.cpp)
    if c < 32 or c >= 48 or tint <= 0: return c
    i = c - 32
    if tint == 1: return 96 + max(0, i - 2)
    if tint == 2: return 128 + max(0, i - 2)
    return c if (x + y) & 1 else 128 + max(0, i - 2)

def ship(frame, tint, bg=(10, 12, 16)):
    segs = glb.sprite(it[282 + frame][1])
    w = max(x + len(p) for x, y, p in segs); h = max(y for x, y, p in segs) + 1
    im = Image.new('RGB', (w, h), bg)
    for x, y, px in segs:
        for i, c in enumerate(px): im.putpixel((x + i, y), rgb(tint_px(c, tint, x + i, y)))
    return im

# the ship, level (frame 3 of 7), in the four seats' colours, at 1x and 8x
S = 8; names = ['host: red (the game\'s)', 'seat 2: green', 'seat 3: blue', 'seat 4: "purple"']
ships = [ship(3, t) for t in range(4)]
w, h = ships[0].size
pad = 16
big = Image.new('RGB', (4 * w * S + 5 * pad, h * S + 2 * pad), (10, 12, 16))
for i, s in enumerate(ships):
    big.paste(s.resize((w * S, h * S), Image.NEAREST), (pad + i * (w * S + pad), pad))
big.save(f'{OUT}/ships-8x.png')
# the palette: 16 x 16 swatches, the three ramps outlined
Z = 22
im = Image.new('RGB', (16 * Z + 1, 16 * Z + 1), (0, 0, 0)); d = ImageDraw.Draw(im)
for c in range(256):
    x, y = (c % 16) * Z, (c // 16) * Z
    d.rectangle([x + 1, y + 1, x + Z - 1, y + Z - 1], fill=rgb(c))
for start, col in ((32, (255, 255, 255)), (96, (255, 255, 255)), (128, (255, 255, 255))):
    y = (start // 16) * Z
    d.rectangle([0, y, 16 * Z, y + Z], outline=col, width=2)
im.save(f'{OUT}/palette.png')
for start in (32, 96, 128): print(start, [rgb(c) for c in range(start, start + 16, 3)])
