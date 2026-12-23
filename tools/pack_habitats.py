#!/usr/bin/env python3
"""The painted pictures (habitats and spooky sceneries) as one SD pack.

    python tools/pack_habitats.py --from <TamaAnimal>/build

They were painted for Tamanimals (the owner's own project, same engine; see
tools/gen/habitats.py and hd_scenes.py there). They hold no creatures. This copies
habNN.bin and scnNN.bin to build/habitats/ and writes web/sprites-habitats.pak,
which the installer sends to /mons/ on the card.

It also carries the seven biome pictures (bio0..bio6.bin, tools/make_biome_pictures.py), which the firmware shows
in place of the drawn sceneries. --from is only needed to refresh the 48 from Tamanimals: with no --from the
habitats and sceneries already in build/habitats are used as they are.
"""
import argparse
import glob
import os
import shutil

from pack_bundle import write_pak

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '..', 'build', 'habitats')
PAK = os.path.join(HERE, '..', 'web', 'sprites-habitats.pak')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--from', dest='src', help='the build folder of Tamanimals (to refresh the 48 pictures)')
    a = ap.parse_args()
    os.makedirs(OUT, exist_ok=True)
    if a.src:
        found = (glob.glob(os.path.join(a.src, 'habitats', 'hab[0-9][0-9].bin'))
                 + glob.glob(os.path.join(a.src, 'scenes', 'scn[0-9][0-9].bin')))
        for f in found:
            shutil.copy(f, OUT)
    have = (glob.glob(os.path.join(OUT, 'hab[0-9][0-9].bin')) + glob.glob(os.path.join(OUT, 'scn[0-9][0-9].bin')))
    if len(have) != 48:
        raise SystemExit('expected 36 habitats and 12 sceneries, found %d files' % len(have))
    bios = sorted(glob.glob(os.path.join(HERE, '..', 'build', 'biomes', 'bio[0-6].bin')))
    if len(bios) != 7:
        raise SystemExit('expected the 7 biome pictures: run tools/make_biome_pictures.py first')
    files = sorted(have) + bios
    write_pak(PAK, files)
    print('%d pictures, %d bytes' % (len(files), os.path.getsize(PAK)))


if __name__ == '__main__':
    main()
