"""The boss fight's two screens at one moment, and under them each screen's Boss bar enlarged, one above the other,
with a line where the bars end.

  boss.py HOST.ppm GUEST.ppm OUT.png
"""
import os, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont

FONTS = os.path.expanduser('~/.cache/wcwalk/fonts')
f = ImageFont.truetype(os.path.join(FONTS, 'ChakraPetch-SemiBold.ttf'), 17)
BG, FG, MUTED = (16, 20, 18), (235, 238, 232), (127, 165, 141)
h, g, out = Image.open(sys.argv[1]).convert('RGB'), Image.open(sys.argv[2]).convert('RGB'), sys.argv[3]
W, GAP, LH = 640, 6, 26
BAR = (0, 450, 520, 472)                          # the HUD's Boss bar (640 x 480 picture)
K = (2 * W + GAP) / (BAR[2] - BAR[0])
bh = round((BAR[3] - BAR[1]) * K)
c = Image.new('RGB', (2 * W + GAP, LH + 480 + 2 * (LH + bh) + 8), BG)
d = ImageDraw.Draw(c)
for i, (im, lab) in enumerate(((h, "HOST'S SCREEN"), (g, "GUEST'S SCREEN"))):
    c.paste(im, (i * (W + GAP), LH)); d.text((i * (W + GAP) + 6, 3), lab, font=f, fill=FG)
ends = []
for i, (im, lab) in enumerate(((h, "HOST'S BOSS BAR (enlarged)"), (g, "GUEST'S BOSS BAR"))):
    y = LH + 480 + 8 + i * (LH + bh)
    d.text((6, y + 3), lab, font=f, fill=FG)
    bar = im.crop(BAR)
    c.paste(bar.resize((2 * W + GAP, bh), Image.NEAREST), (0, y + LH))
    # where the bar ends: the last column of its blue (the picture behind it is the sky's pink: red over blue)
    a = np.asarray(bar, int)
    row = a[a.shape[0] // 2]
    lit = np.nonzero(row[:, 2] - row[:, 0] > 20)[0]
    ends.append(int(lit.max()) if len(lit) else 0)
x = round((max(ends) + 1) * K)
d.line([(x, LH + 480 + 8), (x, c.height)], fill=(240, 192, 74), width=2)
c.save(out)
print(out, 'bar ends (pixels of the 640 picture):', ends)
