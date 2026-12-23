#!/usr/bin/env python3
"""The six biome battle backdrops (day and night) -> tools/backs/*.png, which gen_backs.py packs into backs.h.

    python3 tools/make_battle_backs.py && python3 tools/gen_backs.py

The pictures (tools/assets/backs/<biome>.png, 480x224) were generated for this project with ComfyUI
(Z-Image Turbo, pixel-art prompts: a wide side view with a clear open ground, no characters), one
daylight picture per biome. This script shrinks each to the 240x112 battle panel, reduces it to a small
palette and removes stray pixels (the drawing side draws runs of one colour, so flat areas are cheap),
and makes the night version by tinting the day one. The eight gym arenas (tools/backs/ARENA *.png) are
drawn by tools/gen_arenas.py and are not touched here.
"""
import os
from collections import Counter
from PIL import Image, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, 'assets', 'backs')
OUT = os.path.join(HERE, 'backs')
W, H = 240, 112
COLORS = 32
# biome (dex.h order) -> (picture, file name gen_backs.py reads)
BIOMES = [('meadow', 'TALL GRASS'), ('beach', 'BEACH'), ('forest', 'PATH'),
          ('volcano', 'CAVE'), ('mountain', 'MOUNTAIN'), ('snow', 'SNOW')]


def day(path):
    im = Image.open(path).convert('RGB').resize((W, H), Image.BOX)
    im = im.quantize(colors=COLORS, method=Image.MEDIANCUT, dither=Image.NONE).convert('RGB')
    px = im.load()
    out = im.copy()
    op = out.load()
    for y in range(1, H - 1):              # a 3x3 mode filter: a pixel alone in its colour takes the commonest neighbour
        for x in range(1, W - 1):
            n = [px[x + dx, y + dy] for dy in (-1, 0, 1) for dx in (-1, 0, 1) if dx or dy]
            if px[x, y] not in n:
                op[x, y] = Counter(n).most_common(1)[0][0]
    return out


def night(im):
    out = Image.new('RGB', im.size)
    out.putdata([(int(r * 0.30) + 6, int(g * 0.36) + 10, int(b * 0.60) + 34) for r, g, b in im.getdata()])
    return out


def main():
    for pic, name in BIOMES:
        d = day(os.path.join(SRC, pic + '.png'))
        d.save(os.path.join(OUT, name + '.png'), optimize=True)
        night(d).save(os.path.join(OUT, name + ' NIGHT.png'), optimize=True)
        print(name, len(set(d.getdata())), 'colours')


if __name__ == '__main__':
    main()
