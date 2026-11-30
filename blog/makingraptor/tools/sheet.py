import sys
from PIL import Image, ImageDraw
d, frames, out = sys.argv[1], [int(v) for v in sys.argv[2].split(',')], sys.argv[3]
cols = 4; W, H = 320, 200
rows = (len(frames) + cols - 1) // cols
sheet = Image.new('RGB', (cols * (2 * W + 12), rows * (H + 14)), (40, 40, 40)); dr = ImageDraw.Draw(sheet)
for i, f in enumerate(frames):
    x, y = (i % cols) * (2 * W + 12), (i // cols) * (H + 14)
    for j, p in enumerate(('host/h', 'guest/g')):
        try: sheet.paste(Image.open(f'{d}/{p}{f:04d}.ppm'), (x + j * (W + 2), y + 14))
        except FileNotFoundError: pass
    dr.text((x + 2, y + 1), str(f), fill=(255, 255, 0))
sheet = sheet.resize((sheet.width // 2, sheet.height // 2))
sheet.save(out)
