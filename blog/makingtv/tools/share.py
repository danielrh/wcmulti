"""The post's share image (1280 x 720): both screens at one moment (clips.py's still, wide), with a title band.

  share.py STILL.png OUT.jpg
"""
import os, sys
from PIL import Image, ImageDraw, ImageFont

FONTS = os.path.expanduser('~/.cache/wcwalk/fonts')
def font(name, size):
    p = os.path.join(FONTS, name)
    return ImageFont.truetype(p if os.path.exists(p) else '/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf', size)

src, out = sys.argv[1], sys.argv[2]
im = Image.open(src).convert('RGB')
W, H = 1280, 720
im = im.resize((W, round(im.height * W / im.width)), Image.LANCZOS)
c = Image.new('RGB', (W, H), (15, 20, 17))
c.paste(im, (0, H - im.height))
d = ImageDraw.Draw(c)
band = H - im.height
d.text((28, band * 0.40), 'Terminal Velocity co-op', font=font('ChakraPetch-Bold.ttf', 78), fill=(235, 238, 232), anchor='lm')
d.text((30, band * 0.80), 'Two pilots, one planet: each machine runs the whole game', font=font('IBMPlexSans.ttf', 30), fill=(127, 165, 141), anchor='lm')
c.save(out, quality=86)
print(out)
