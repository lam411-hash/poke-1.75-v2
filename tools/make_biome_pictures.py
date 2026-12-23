#!/usr/bin/env python3
"""The seven drawn biomes as painted pictures (bio0.bin .. bio6.bin), for the SD card.

The pictures (tools/assets/biomes/bioN.png, 466 x 466, N = the Biome enum: meadow, beach, forest, volcano,
mountain, snow, graveyard) were generated with ComfyUI (Z-Image Turbo, pixel-art prompts, one daylight picture
per biome: the firmware dims it for the night, like the habitats). The firmware draws one instead of the drawn
scenery when the card has it, and the drawn scenery otherwise.

TSCN, as the habitats (sdmon.h): "TSCN", u16 w, u16 h, u16 0 (no lamp runs), then w*h RGB565 little endian.

    python tools/make_biome_pictures.py                    # build/biomes/bio*.bin
    python tools/make_biome_pictures.py --copy-to some/mons   # and into a folder (emulator previews)
"""
import argparse
import os
import shutil
import struct

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, 'assets', 'biomes')
OUT = os.path.join(HERE, '..', 'build', 'biomes')
BIOMES = 7


def tscn(png):
    im = Image.open(png).convert('RGB')
    if im.size != (466, 466):
        im = im.resize((466, 466), Image.LANCZOS)
    w, h = im.size
    px = bytearray()
    for r, g, b in im.getdata():
        px += struct.pack('<H', ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3))
    return b'TSCN' + struct.pack('<HHH', w, h, 0) + bytes(px)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--copy-to')
    a = ap.parse_args()
    os.makedirs(OUT, exist_ok=True)
    for n in range(BIOMES):
        src = os.path.join(SRC, 'bio%d.png' % n)
        if not os.path.exists(src):
            raise SystemExit('missing %s' % src)
        dst = os.path.join(OUT, 'bio%d.bin' % n)
        with open(dst, 'wb') as f:
            f.write(tscn(src))
        if a.copy_to:
            shutil.copy(dst, a.copy_to)
    print('%d pictures in %s' % (BIOMES, os.path.normpath(OUT)))


if __name__ == '__main__':
    main()
