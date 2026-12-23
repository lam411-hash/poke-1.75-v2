#!/usr/bin/env python3
"""Reference hashes for web/spritecollab.js: it must produce the same bytes as pack_pmd.py / make_thumbs.py.

    python3 tools/check_spritecollab.py

Prints the SHA-256 prefix of a few sprites and their thumbnails as the Python packers build them.
Compare with the same numbers from the installer page (serve web/ with `python3 -m http.server`,
open it, and run in the console):

    const h = async (u) => [...new Uint8Array(await crypto.subtle.digest('SHA-256', u))]
        .map((b) => b.toString(16).padStart(2, '0')).join('').slice(0, 16);
    for (const [d, o] of [[25, {}], [25, { shiny: true }], [6, { form: '0001' }], [1, {}]]) {
      const r = await SpriteCollab.packSprite(d, o);
      console.log(d, JSON.stringify(o), r.bytes.length, await h(r.bytes), await h(SpriteCollab.thumbBlob(r.idle)));
    }
"""
import hashlib
import os
import struct
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import make_thumbs   # noqa: E402
import pack_pmd      # noqa: E402


def sha(b):
    return hashlib.sha256(b).hexdigest()[:16]


def main():
    out = tempfile.mkdtemp()
    pack_pmd.CACHE = tempfile.mkdtemp()
    for dex, kw, name in [(25, {}, 'p025'), (25, {'shiny': True}, 'ps025'), (6, {'form': '0001'}, 'm006'), (1, {}, 'p001')]:
        pack_pmd.pack(dex, out_dir=out, **kw)
        path = os.path.join(out, name + '.bin')
        data = open(path, 'rb').read()
        w, h, pal, px = make_thumbs.read_pmd_idle_frame0(path)
        nw, nh, npal, nd = make_thumbs.shrink(w, h, pal, px)
        thumb = struct.pack('<3B', nw, nh, len(npal)) + struct.pack('<%dH' % len(npal), *npal) + nd
        print(dex, kw, len(data), sha(data), sha(thumb))


if __name__ == '__main__':
    main()
