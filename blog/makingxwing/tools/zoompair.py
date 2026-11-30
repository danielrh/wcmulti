"""A close-up of the same frame twice: the game's own 320x200 (each pixel four) beside the 640x400, cropped to a box of
the 640 grid and zoomed (nearest).

  zoompair.py OUT.png LOW.ppm HIGH.ppm x0,y0,x1,y1 ZOOM [left label] [right label]    (also OUT-tall.png, stacked)
"""
import sys
from PIL import Image, ImageDraw, ImageFont
out, low, high, box, zoom = sys.argv[1], sys.argv[2], sys.argv[3], tuple(int(v) for v in sys.argv[4].split(',')), int(sys.argv[5])
labels = (sys.argv[6] if len(sys.argv) > 6 else "THE GAME'S OWN 320x200", sys.argv[7] if len(sys.argv) > 7 else "640x400")
L = Image.open(low).convert('RGB')
if L.size != (640, 400): L = L.resize((640, 400), Image.NEAREST)
H = Image.open(high).convert('RGB')
w, h = (box[2] - box[0]) * zoom, (box[3] - box[1]) * zoom
font = ImageFont.load_default(size=13); LH, GAP = 18, 6
c = Image.new('RGB', (2 * w + GAP, h + LH), (16, 20, 18)); d = ImageDraw.Draw(c); d.fontmode = "1"
for i, im in enumerate((L, H)):
    c.paste(im.crop(box).resize((w, h), Image.NEAREST), (i * (w + GAP), LH))
    d.text((i * (w + GAP) + 4, 2), labels[i], fill=(235, 238, 232), font=font)
c.save(out)
# (and stacked, for a phone's narrow column: OUT-tall.png)
t = Image.new('RGB', (w, 2 * (h + LH) + GAP), (16, 20, 18)); d = ImageDraw.Draw(t); d.fontmode = "1"
for i, im in enumerate((L, H)):
    y = i * (h + LH + GAP)
    t.paste(im.crop(box).resize((w, h), Image.NEAREST), (0, y + LH))
    d.text((4, y + 2), labels[i], fill=(235, 238, 232), font=font)
t.save(out[:-4] + '-tall.png')
print(out, c.size, t.size)
