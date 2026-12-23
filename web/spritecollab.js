// Builds the board's sprite files in the browser, straight from PMD SpriteCollab.
//
// This is tools/pack_pmd.py and tools/make_thumbs.py in JavaScript. The project does not host
// those sprites any more: the installer downloads each species' sheets from SpriteCollab on the
// player's own machine, converts them to the board's TPK2 format and sends them over USB.
// The two packers must produce the same bytes: tools/check_spritecollab.py compares them.
//
// TPK2 (little-endian): "TPK2", u8 nActs, u16 palCount, u16 pal[] (RGB565), then per action
//   u8 id, u8 w, u8 h, u8 nFrames, u16 ms[nFrames], u8 data[w*h*nFrames] (0xFF transparent).
(function () {
  const BASE = 'https://raw.githubusercontent.com/PMDCollab/SpriteCollab/master/sprite';
  const SLOW = 1.4, MIN_MS = 70, ALPHA_T = 128, CELL = 40;
  // [id, action name, sheet row]; sheet rows: 0 down, 2 right, 6 left
  const ACTIONS = [[0, 'Idle', 0], [1, 'Walk', 6], [2, 'Walk', 2], [3, 'Sleep', 0], [4, 'Eat', 0],
                   [5, 'Hurt', 0], [6, 'Attack', 0], [7, 'Pose', 0], [8, 'Hop', 0], [9, 'Nod', 0],
                   [10, 'DeepBreath', 0], [11, 'Sit', 0]];

  const pad = (n, w) => String(n).padStart(w, '0');
  // Python's round() goes to the even number on a tie; the Python packer is the reference.
  function pyRound(x) {
    const f = Math.floor(x), d = x - f;
    if (d < 0.5) return f;
    if (d > 0.5) return f + 1;
    return f % 2 === 0 ? f : f + 1;
  }
  const rgb565 = (r, g, b) => ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
  const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

  // null on 404 (the file does not exist); throws when it still fails after retries
  async function get(url) {
    for (let t = 0; t < 6; t++) {
      try {
        const r = await fetch(url);
        if (r.status === 404) return null;
        if (r.ok) return r;
      } catch (e) { /* retry */ }
      await sleep(300 * (t + 1) * (t + 1));
    }
    throw new Error('could not download ' + url);
  }

  const kid = (el, tag) => Array.prototype.find.call(el.children, (c) => c.tagName === tag);

  function parseAnims(text) {
    const doc = new DOMParser().parseFromString(text, 'application/xml');
    const list = kid(doc.documentElement, 'Anims');
    const anims = {};
    for (const a of list.children) {
      const name = kid(a, 'Name').textContent;
      const fw = kid(a, 'FrameWidth');
      if (!fw) {
        const copy = kid(a, 'CopyOf');
        if (copy) anims[name] = { copy: copy.textContent };
        continue;
      }
      anims[name] = {
        w: parseInt(fw.textContent, 10), h: parseInt(kid(a, 'FrameHeight').textContent, 10),
        durs: Array.prototype.map.call(kid(a, 'Durations').children, (d) => parseInt(d.textContent, 10)),
        name,
      };
    }
    for (const k of Object.keys(anims)) if (anims[k].copy) anims[k] = anims[anims[k].copy] || null;
    return anims;
  }

  async function decode(blob) {
    const bmp = await createImageBitmap(blob, { premultiplyAlpha: 'none', colorSpaceConversion: 'none' });
    const c = document.createElement('canvas');
    c.width = bmp.width; c.height = bmp.height;
    const x = c.getContext('2d', { willReadFrequently: true });
    x.drawImage(bmp, 0, 0);
    const out = { w: bmp.width, h: bmp.height, d: x.getImageData(0, 0, bmp.width, bmp.height).data };
    if (bmp.close) bmp.close();
    return out;
  }

  // One sprite -> { bytes: Uint8Array (a TPK2 file), idle: {w, h, pal (RGB565[]), data} (Idle frame 0) }.
  // opt.shiny: the shiny palette folder; opt.form: a form folder ('0001' = a Mega).
  async function packSprite(dex, opt) {
    opt = opt || {};
    const sub = opt.form ? '/' + opt.form : (opt.shiny ? '/0000/0001' : '');
    const base = BASE + '/' + pad(dex, 4) + sub;
    const xr = await get(base + '/AnimData.xml');
    if (!xr) throw new Error('no AnimData.xml');
    const anims = parseAnims(await xr.text());

    const colmap = new Map(), pal = [], sheets = {}, packed = [];
    for (const [aid, name, row] of ACTIONS) {
      const an = anims[name];
      if (!an) continue;
      if (!(an.name in sheets)) {
        const pr = await get(base + '/' + an.name + '-Anim.png');
        sheets[an.name] = pr ? await decode(await pr.blob()) : null;
      }
      const im = sheets[an.name];
      if (!im) continue;
      const rows = Math.floor(im.h / an.h);
      const r = rows > row ? row : 0;
      const nf = Math.min(an.durs.length, Math.floor(im.w / an.w), 24);
      const data = new Uint8Array(an.w * an.h * nf);
      let o = 0;
      for (let i = 0; i < nf; i++) {
        for (let y = 0; y < an.h; y++) {
          let p = ((r * an.h + y) * im.w + i * an.w) * 4;
          for (let x = 0; x < an.w; x++, p += 4) {
            if (im.d[p + 3] < ALPHA_T) { data[o++] = 0xFF; continue; }
            const k = im.d[p] | (im.d[p + 1] << 8) | (im.d[p + 2] << 16);
            let idx = colmap.get(k);
            if (idx === undefined) {
              if (pal.length >= 255) {
                let best = -1, bd = Infinity;
                for (const [c2, i2] of colmap) {
                  const dr = (c2 & 255) - im.d[p], dg = ((c2 >> 8) & 255) - im.d[p + 1], db = ((c2 >> 16) & 255) - im.d[p + 2];
                  const dd = dr * dr + dg * dg + db * db;
                  if (dd < bd) { bd = dd; best = i2; }
                }
                idx = best;
              } else { idx = pal.length; pal.push(k); }
              colmap.set(k, idx);
            }
            data[o++] = idx;
          }
        }
      }
      const ms = an.durs.slice(0, nf).map((d) => Math.max(MIN_MS, pyRound(d * 1000 / 60 * SLOW)));
      packed.push({ aid, w: an.w, h: an.h, nf, ms, data });
    }
    if (!packed.some((p) => p.aid === 0)) throw new Error('no Idle');

    let size = 4 + 1 + 2 + pal.length * 2;
    for (const p of packed) size += 4 + p.nf * 2 + p.data.length;
    const out = new Uint8Array(size), dv = new DataView(out.buffer);
    out.set([0x54, 0x50, 0x4B, 0x32], 0);                 // "TPK2"
    out[4] = packed.length; dv.setUint16(5, pal.length, true);
    let q = 7;
    const pal565 = pal.map((k) => rgb565(k & 255, (k >> 8) & 255, (k >> 16) & 255));
    for (const c of pal565) { dv.setUint16(q, c, true); q += 2; }
    let idle = null;
    for (const p of packed) {
      out[q++] = p.aid; out[q++] = p.w; out[q++] = p.h; out[q++] = p.nf;
      for (const m of p.ms) { dv.setUint16(q, m, true); q += 2; }
      out.set(p.data, q); q += p.data.length;
      if (p.aid === 0) idle = { w: p.w, h: p.h, pal: pal565, data: p.data.subarray(0, p.w * p.h) };
    }
    return { bytes: out, idle };
  }

  // The 40x40 gallery thumbnail blob of a species (tools/make_thumbs.py shrink()).
  function thumbBlob(idle) {
    if (!idle) return new Uint8Array([0, 0, 0]);
    const { w, h, pal, data } = idle;
    const scale = Math.min(CELL / w, CELL / h, 1.0);
    const nw = Math.max(1, pyRound(w * scale)), nh = Math.max(1, pyRound(h * scale));
    const used = new Map(), np = [], px = new Uint8Array(nw * nh);
    let o = 0;
    for (let y = 0; y < nh; y++) {
      const sy = scale < 1 ? Math.min(h - 1, Math.floor(y / scale)) : y;
      for (let x = 0; x < nw; x++) {
        const sx = scale < 1 ? Math.min(w - 1, Math.floor(x / scale)) : x;
        const i = data[sy * w + sx];
        if (i === 0xFF) { px[o++] = 0xFF; continue; }
        const c = pal[i];
        if (!used.has(c)) { used.set(c, np.length); np.push(c); }
        px[o++] = used.get(c);
      }
    }
    const out = new Uint8Array(3 + np.length * 2 + px.length), dv = new DataView(out.buffer);
    out[0] = nw; out[1] = nh; out[2] = np.length;
    np.forEach((c, i) => dv.setUint16(3 + i * 2, c, true));
    out.set(px, 3 + np.length * 2);
    return out;
  }

  // thumbs.bin ("TPTH") for the whole dex: blobs is { dex: Uint8Array }; a species without one
  // keeps its slot with an empty blob, so every later offset stays right.
  function buildThumbs(blobs, dexCount) {
    const empty = new Uint8Array([0, 0, 0]);
    const parts = [];
    for (let d = 1; d <= dexCount; d++) parts.push(blobs[d] || empty);
    const head = 4 + 2 + 4 * dexCount;
    let total = head;
    for (const b of parts) total += b.length;
    const out = new Uint8Array(total), dv = new DataView(out.buffer);
    out.set([0x54, 0x50, 0x54, 0x48], 0);                 // "TPTH"
    dv.setUint16(4, dexCount, true);
    let pos = head;
    parts.forEach((b, i) => { dv.setUint32(6 + i * 4, pos, true); out.set(b, pos); pos += b.length; });
    return out;
  }

  // run fn over items with at most `n` in flight
  async function pool(items, n, fn) {
    let next = 0;
    const worker = async () => { while (next < items.length) { const i = next++; await fn(items[i], i); } };
    await Promise.all(Array.from({ length: Math.min(n, items.length) }, worker));
  }

  window.SpriteCollab = { packSprite, thumbBlob, buildThumbs, pool, pyRound };
})();
