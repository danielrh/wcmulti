"""The same frame flipping between the game's own 320x200 (each pixel four) and 640x400, labelled, 0.9 s each.

  flip.py OUT.gif LOW.ppm HIGH.ppm
"""
import sys
from PIL import Image, ImageDraw, ImageFont
out, low, high = sys.argv[1:4]
font = ImageFont.load_default(size=13); LH = 18
frames = []
for label, im in (("THE GAME'S OWN 320x200", Image.open(low).convert('RGB').resize((640, 400), Image.NEAREST)),
                  ("640x400", Image.open(high).convert('RGB'))):
    c = Image.new('RGB', (640, 400 + LH), (16, 20, 18)); d = ImageDraw.Draw(c); d.fontmode = "1"
    c.paste(im, (0, LH)); d.text((4, 2), label, fill=(235, 238, 232), font=font)
    frames.append(c.quantize(256, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE) if len(c.getcolors(1 << 20)) > 256 else c.convert('P', palette=Image.Palette.ADAPTIVE, colors=256))
frames[0].save(out, save_all=True, append_images=frames[1:], duration=900, loop=0)
print(out)
