"""!tvspanmap's frame (NAME-pic.ppm, NAME-ids.pgm: each pixel the span routine's twin that drew it) as a picture: the
frame, and the same frame painted by routine, at the screen's shape (the game's 640 x 240, each row shown twice).
And the shadows' 64 x 64 mask (NAME-mask.pgm) enlarged.

  spanmap.py DUMPDIR/NAME OUTDIR [--crop x0,y0,x1,y1]   -> OUTDIR/NAME-paint.png, NAME-frame.png, NAME-mask.png
"""
import argparse, os
import numpy as np
from PIL import Image

# by SpanId (src/cpu/wcnet_tv_sig.h): what each draws, its colour here
KINDS = {
    1: ('perspective, 64x64 texture', (240, 192, 74)), 3: ('perspective, 64x64 texture', (240, 192, 74)),
    2: ('perspective, 256x256 texture', (95, 211, 141)), 4: ('perspective, 256x256 texture', (95, 211, 141)),
    5: ('flat-lit, divide at the ends', (143, 163, 255)), 6: ('see-through (colour 0 skipped)', (90, 200, 230)),
    7: ('craft: depth-tested, lit', (239, 100, 90)), 8: ('one colour', (200, 200, 200)),
    13: ('cockpit copy (each byte doubled)', (178, 120, 220)),
}

def main():
    ap = argparse.ArgumentParser(); ap.add_argument('base'); ap.add_argument('outdir'); ap.add_argument('--crop')
    a = ap.parse_args()
    name = os.path.basename(a.base)
    pic = np.array(Image.open(a.base + '-pic.ppm').convert('RGB'))
    ids = np.array(Image.open(a.base + '-ids.pgm'))
    h = ids.shape[0]; pic = pic[:h]
    grey = (pic.mean(axis=2, keepdims=True) * 0.35).astype(np.uint8).repeat(3, axis=2)
    paint = grey.copy()
    shade = 0.55 + 0.45 * pic.mean(axis=2, keepdims=True) / 255.0      # (the texture still shows through the colour)
    for k, (_, col) in KINDS.items():
        m = ids == k
        paint[m] = (np.array(col)[None, :] * shade[m]).clip(0, 255).astype(np.uint8)
    counts = {k: int((ids == k).sum()) for k in range(256) if (ids == k).any()}
    print(name, h, 'rows; pixels by routine:', counts, 'of', ids.size)
    for tag, arr in (('frame', pic), ('paint', paint)):
        im = Image.fromarray(arr).resize((arr.shape[1], arr.shape[0] * 2), Image.NEAREST)   # (rows doubled, as shown)
        if a.crop: im = im.crop(tuple(int(v) for v in a.crop.split(',')))
        im.save(os.path.join(a.outdir, f'{name}-{tag}.png'))
    if os.path.exists(a.base + '-mask.pgm'):
        m = np.array(Image.open(a.base + '-mask.pgm'))
        rgb = np.where(m[..., None] > 0, np.array([235, 238, 232]), np.array([30, 40, 34])).astype(np.uint8)
        Image.fromarray(rgb).resize((384, 384), Image.NEAREST).save(os.path.join(a.outdir, f'{name}-mask.png'))
    print('written to', a.outdir)

if __name__ == '__main__':
    main()
