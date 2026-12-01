"""The shadows' 64 x 64 masks (spanmap's NAME-mask.pgm: the buffer as the frame's last shadow left it) in a row, 3x,
labelled by the setting they were read under.

  masks.py OUT.png PENTIUM1.pgm ... [486.pgm: the last one, read with Shadows 486]
"""
import os, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont

FONTS = os.path.expanduser('~/.cache/wcwalk/fonts')
f = ImageFont.truetype(os.path.join(FONTS, 'ChakraPetch-SemiBold.ttf'), 15)
out, srcs = sys.argv[1], sys.argv[2:]
S, GAP, LH = 192, 10, 24
c = Image.new('RGB', (len(srcs) * (S + GAP) - GAP, S + LH), (16, 20, 18))
d = ImageDraw.Draw(c)
for i, p in enumerate(srcs):
    m = np.array(Image.open(p))
    rgb = np.where(m[..., None] > 0, np.array([235, 238, 232]), np.array([34, 46, 39])).astype(np.uint8)
    c.paste(Image.fromarray(rgb).resize((S, S), Image.NEAREST), (i * (S + GAP), LH))
    d.text((i * (S + GAP) + 2, 3), 'SHADOWS: 486' if i == len(srcs) - 1 else 'SHADOWS: PENTIUM', font=f,
           fill=(235, 238, 232) if i < len(srcs) - 1 else (127, 165, 141))
c.save(out)
print(out, c.size)
