"""The 640x400 picture's layers (!t640layers=<name>: <name>-low, -window, -scene, -out) as the post's figures
layers-1..4.png, and quarters.png: the scene with the four 320x189 quarters it is drawn in marked.

  layers.py DIR/NAME OUTDIR
"""
import sys
from PIL import Image, ImageDraw, ImageFont
base, out = sys.argv[1], sys.argv[2]
for i, n in enumerate(('low', 'window', 'scene', 'out'), 1):
    Image.open(f'{base}-{n}.ppm').convert('RGB').save(f'{out}/layers-{i}.png')
q = Image.open(f'{base}-scene.ppm').convert('RGB')
d = ImageDraw.Draw(q); d.fontmode = "1"
font = ImageFont.load_default(size=28)
ink = (240, 192, 74)
for x in range(0, 640, 8): d.line([(x, 189), (x + 4, 189)], fill=ink, width=2)      # (dashed: the quarters' borders)
for y in range(0, 378, 8): d.line([(320, y), (320, y + 4)], fill=ink, width=2)
d.rectangle([0, 0, 639, 377], outline=ink, width=2)                                   # (the window, 640x378)
for n, (x, y) in enumerate(((0, 0), (320, 0), (0, 189), (320, 189)), 1):
    d.text((x + 10, y + 6), str(n), fill=ink, font=font)
q.save(f'{out}/quarters.png')
print('layers-1..4.png, quarters.png')
