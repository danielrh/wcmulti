"""The post's share picture (1280x720): one frame at the game's own 320x200 (each pixel four) and at 640x400, halves
side by side, a title beside.   share.py OUT.jpg LOW.ppm HIGH.ppm"""
import sys, glob
from PIL import Image, ImageDraw, ImageFont
out, low, high = sys.argv[1:4]
L = Image.open(low).convert('RGB').resize((640, 400), Image.NEAREST); H = Image.open(high).convert('RGB')
c = Image.new('RGB', (1280, 720), (15, 20, 17))
c.paste(L.crop((0, 0, 320, 400)).resize((480, 600), Image.NEAREST), (40, 80))      # (the left half of the frame: 320)
c.paste(H.crop((320, 0, 640, 400)).resize((480, 600), Image.NEAREST), (524, 80))   # (the right half: 640)
d = ImageDraw.Draw(c)
fp = (glob.glob('/usr/share/fonts/**/DejaVuSans-Bold.ttf', recursive=True) or [None])[0]
big = ImageFont.truetype(fp, 40) if fp else ImageFont.load_default(size=40)
small = ImageFont.truetype(fp.replace('-Bold', ''), 22) if fp else ImageFont.load_default(size=22)
d.text((40, 30), "320x200", fill=(221, 229, 223), font=small); d.text((524, 30), "640x400", fill=(240, 192, 74), font=small)
for i, line in enumerate(('X-WING', 'AT', '640x400')): d.text((1030, 250 + i * 52), line, fill=(240, 192, 74), font=big)
for i, line in enumerate(('the same frame,', 'twice the pixels')): d.text((1030, 420 + i * 30), line, fill=(221, 229, 223), font=small)
c.save(out, quality=88)
