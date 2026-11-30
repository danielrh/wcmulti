"""The compositing, step by step, from !raplayers' pair (<prefix><f>-game.ppm before the layer draws the other pilot,
-ours.ppm after) and !rapshot's final frame (the next frame's top holds this frame's finished picture).

  layers.py OUTDIR PREFIX(dir/L) FINALPREFIX(dir/h) FRAME CROP(x0,y0,x1,y1)
"""
import sys
from PIL import Image, ImageChops
out, pre, fin, f = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4])
crop = tuple(int(v) for v in sys.argv[5].split(','))
game = Image.open(f'{pre}{f:04d}-game.ppm').convert('RGB')
ours = Image.open(f'{pre}{f:04d}-ours.ppm').convert('RGB')
final = Image.open(f'{fin}{f + 1:04d}.ppm').convert('RGB')
diff = ImageChops.difference(game, ours).convert('L').point(lambda v: 255 if v else 0)
print('layer pixels', diff.histogram()[255])
dim = Image.blend(game, Image.new('RGB', game.size, (0, 0, 0)), 0.72)
alone = Image.composite(ours, dim, diff)
half = Image.composite(Image.blend(game, ours, 0.5), game, diff)
steps = [('1  the game\'s own frame', game), ('2  what the layer draws', alone),
         ('3  drawn into the frame (50%)', half), ('4  the finished frame', final)]
for i, (label, im) in enumerate(steps, 1):
    im = im.crop(crop)
    im.save(f'{out}/layers-{i}.png')
