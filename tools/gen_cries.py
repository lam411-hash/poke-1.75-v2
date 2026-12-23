#!/usr/bin/env python3
"""Creature cries and avatar jingles, composed for this project -> cries.h

    python3 tools/gen_cries.py

Nothing here is taken from any game. A cry is three channels (two pulse voices
and a noise voice) of notes for gbsynth.cpp, and there are only a few dozen
BASE cries; every species reuses one and bends it with two numbers, a PITCH added
to every pulse frequency and a TEMPO that scales how long the pulse notes last
(256 = as written). Neighbouring dex numbers share a base and differ in pitch and
tempo, so an evolution line sounds related.

The same tables also hold eight short jingles, one per player avatar, played with
the pseudo dex number CRY_AVATAR_DEX + avatar (see cry.cpp). They are the last
eight bases and are never chosen for a species.

Frequencies are written in Hz and converted to the Game Boy 11-bit register.
Duration of one frame is 1/59.73 s.
"""
import os

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '..', 'cries.h')

CRY_DEX = 251
AVATAR_DEX = 1000


def reg(hz):
    return max(1, min(2047, int(round(2048 - 131072.0 / hz))))


def pn(hz, frames, vol=14, duty=2, env=-1, per=2):
    return (reg(hz), duty, vol, env, per, frames)


def nz(period, frames, vol=10, env=-1, per=3):
    return (period, 2, vol, env, per, frames)


# --- base cries: (pulse 1, pulse 2, noise); pulse 2 is a detuned echo of pulse 1 -----------------
def contour(points, duty, vol=14):
    """points: [(hz, frames)] -> one pulse channel with a fading volume."""
    out = []
    for i, (hz, fr) in enumerate(points):
        out.append(pn(hz, fr, max(4, vol - i * 1), duty, -1, 2 + (i % 3)))
    return out


def echo(ch, detune=0.985, duty=1, drop=3):
    out = []
    for (f, d, v, e, p, fr) in ch:
        hz = 131072.0 / (2048 - f) * detune
        out.append((reg(hz), duty, max(3, v - drop), e, p, fr))
    return out


BASES = {}


def add(name, points, duty, noise=None, detune=0.985, vol=14):
    p1 = contour(points, duty, vol)
    BASES[name] = (p1, echo(p1, detune, (duty + 1) % 4), noise or [])


add('rise',     [(300, 5), (380, 6), (470, 8), (520, 7)], 2, [nz(2, 6, 9)])
add('fall',     [(560, 5), (470, 6), (380, 8), (300, 7)], 2, [nz(3, 6, 9)])
add('chirp',    [(620, 3), (800, 3), (620, 3), (800, 5)], 0)
add('squeak',   [(900, 3), (1100, 4), (900, 3)], 0, vol=13)
add('howl',     [(280, 6), (360, 10), (440, 14), (400, 12), (320, 10)], 2, [nz(4, 12, 7, -1, 5)])
add('growl',    [(120, 6), (150, 6), (110, 8), (140, 6), (100, 9)], 1, [nz(6, 14, 13, -1, 2), nz(8, 10, 12, -1, 3)], 0.97)
add('wobble',   [(420, 4), (480, 4), (420, 4), (480, 4), (420, 4), (480, 4), (400, 6)], 2)
add('stutter',  [(500, 3), (500, 3), (500, 3), (620, 4), (500, 6)], 3, [nz(1, 4, 8)])
add('bellow',   [(200, 8), (230, 10), (200, 12), (170, 10)], 1, [nz(5, 18, 12, -1, 4)], 0.98)
add('twitter',  [(700, 2), (880, 2), (740, 2), (940, 2), (780, 2), (1000, 3), (800, 4)], 0, vol=12)
add('moan',     [(340, 10), (320, 8), (290, 10), (250, 14)], 3, [], 0.99, 12)
add('yip',      [(520, 3), (780, 5), (650, 7)], 2, [nz(2, 4, 8)])
add('roar',     [(180, 5), (260, 6), (220, 8), (300, 6), (200, 12)], 1, [nz(3, 12, 14, -1, 2), nz(5, 12, 12, -1, 4)], 0.96)
add('purr',     [(260, 3), (290, 3), (260, 3), (290, 3), (260, 3), (290, 3), (260, 3), (290, 6)], 3, [nz(7, 20, 6, -1, 5)])
add('hiss',     [(600, 4), (560, 4)], 0, [nz(1, 22, 12, -1, 5)], vol=9)
add('whistle',  [(480, 4), (600, 6), (720, 8), (840, 10)], 2, vol=13)
add('ripple',   [(380, 2), (450, 2), (520, 2), (450, 2), (380, 2), (450, 2), (520, 2), (600, 4)], 0)
add('thud',     [(150, 3), (130, 5)], 1, [nz(6, 6, 14, -1, 1), nz(4, 12, 13, -1, 4)], 0.97, 15)
add('call',     [(440, 8), (440, 3), (590, 12)], 2, [], 0.99)
add('buzz',     [(330, 2), (350, 2), (330, 2), (350, 2), (330, 2), (350, 2), (330, 2), (350, 2)], 3, [nz(1, 10, 6)])
add('trill',    [(660, 2), (740, 2), (660, 2), (740, 2), (660, 2), (740, 2), (900, 6)], 1, vol=12)
add('boom',     [(110, 4), (190, 6), (130, 10)], 1, [nz(8, 16, 15, -1, 3)], 0.96)
add('sigh',     [(520, 4), (500, 8), (440, 10), (360, 12)], 2, [], 0.99, 11)
add('pop',      [(420, 2), (840, 4)], 0, [nz(1, 3, 12, -1, 1)])

BASE_NAMES = list(BASES)

# --- avatar jingles: bright and short, one distinct tune each -----------------------------------
N = {'C4': 262, 'D4': 294, 'E4': 330, 'F4': 349, 'G4': 392, 'A4': 440, 'B4': 494, 'C5': 523, 'D5': 587,
     'E5': 659, 'F5': 698, 'G5': 784, 'A5': 880, 'B5': 988, 'C6': 1047, 'E6': 1319, 'G3': 196, 'C3': 131}


def tune(notes, duty, vol=14, detune=None, bass=None):
    p1 = [pn(N[n], fr, vol, duty, -1, 2) for n, fr in notes]
    p2 = []
    if bass:
        p2 = [pn(N[n], fr, vol - 3, 1, -1, 3) for n, fr in bass]
    return (p1, p2, [])


JINGLES = [
    ('EXPLORER', tune([('C5', 5), ('E5', 5), ('G5', 5), ('C6', 12)], 2, 14, bass=[('C4', 10), ('G3', 15)])),
    ('SKATER',   tune([('E5', 3), ('G5', 3), ('E5', 3), ('A5', 3), ('G5', 3), ('C6', 10)], 0, 13)),
    ('BRAID',    tune([('G5', 4), ('B5', 4), ('D5', 4), ('G5', 4), ('B5', 12)], 2, 12, bass=[('G3', 12), ('D4', 12)])),
    ('SPORTY',   tune([('G4', 6), ('G4', 3), ('C5', 6), ('E5', 14)], 1, 15, bass=[('C4', 9), ('C4', 3), ('E4', 18)])),
    ('SCHOLAR',  tune([('D5', 6), ('F5', 6), ('A5', 14)], 2, 13, bass=[('D4', 12), ('A4', 14)])),
    ('CAMPER',   tune([('C4', 8), ('E4', 8), ('G4', 8), ('E4', 6), ('C5', 12)], 3, 13, bass=[('C3', 20), ('G3', 22)])),
    ('CAPTAIN',  tune([('G4', 5), ('G4', 3), ('C5', 5), ('E5', 5), ('G5', 14)], 1, 15, bass=[('C4', 8), ('E4', 5), ('G4', 20)])),
    ('KID',      tune([('C6', 2), ('E6', 2), ('C6', 2), ('E6', 2), ('C6', 2), ('G5', 4), ('C6', 8)], 0, 12)),
]

# --- which base, pitch and tempo a species gets ---------------------------------------------------
def species(dex):
    line = (dex - 1) // 3                       # neighbours usually share an evolution line
    step = (dex - 1) % 3
    base = (line * 7 + line // 5) % len(BASE_NAMES)
    shift = ((line * 53) % 260) - 130           # each line sits at its own height
    pitch = shift + (2 - step) * 70             # younger forms squeak higher, evolved forms are deeper
    tempo = 190 + ((line * 29) % 90) + step * 55  # and longer-winded
    return base, pitch, tempo


def emit_array(name, ch):
    L = ['static const CryNote %s[%d] = {' % (name, len(ch))]
    for (f, d, v, e, p, fr) in ch:
        L.append('  { %d, %d, %d, %d, %d, %d },' % (f, d, v, e, p, fr))
    L.append('};')
    L.append('')
    return L


def main():
    L = ['// GENERATED by tools/gen_cries.py - do not edit',
         '#pragma once', '#include <stdint.h>', '',
         '// Cries and avatar jingles composed for this project, as note events for gbsynth.cpp.', '',
         'struct CryNote {',
         '  uint16_t freq;     // pulse: Game Boy frequency register; noise: samples per LFSR clock',
         '  uint8_t duty;', '  uint8_t vol;', '  int8_t envDir;', '  uint8_t envPeriod;',
         '  uint8_t frames;    // length in 1/59.73 s, before the species length modifier',
         '};', '']
    allb = [(n, BASES[n]) for n in BASE_NAMES] + [('AV_' + n, t) for n, t in JINGLES]
    for i, (n, (p1, p2, nn)) in enumerate(allb):
        L += emit_array('CRY_%02d_P' % i, p1)
        if p2: L += emit_array('CRY_%02d_Q' % i, p2)
        if nn: L += emit_array('CRY_%02d_N' % i, nn)
    L += ['struct CryBase {', '  const CryNote *p1; uint8_t n1;', '  const CryNote *p2; uint8_t n2;',
          '  const CryNote *nz; uint8_t nn;',
          '  int16_t set1, set2;   // -1, or a pitch that REPLACES the species pitch (pitch_offset)', '};',
          '#define CRY_BASES %d' % len(allb),
          '#define CRY_AVATARS %d' % len(JINGLES),
          '#define CRY_AVATAR_DEX %d   // the pseudo dex number of avatar 0' % AVATAR_DEX,
          'static const CryBase CRY_BASE_TBL[CRY_BASES] = {']
    for i, (n, (p1, p2, nn)) in enumerate(allb):
        L.append('  { CRY_%02d_P, %d, %s, %d, %s, %d, -1, -1 },  // %s' % (
            i, len(p1), ('CRY_%02d_Q' % i) if p2 else 'nullptr', len(p2),
            ('CRY_%02d_N' % i) if nn else 'nullptr', len(nn), n))
    L += ['};', '', 'struct CryMon { uint16_t base; int16_t pitch; uint16_t tempo; };',
          '#define CRY_DEX %d' % CRY_DEX, '// indexed by dex - 1', 'static const CryMon CRY_MON[CRY_DEX] = {']
    for d in range(1, CRY_DEX + 1):
        b, p, t = species(d)
        L.append('  { %d, %d, %d },' % (b, p, t))
    L.append('};')
    with open(OUT, 'w', newline='\n') as f:
        f.write('\n'.join(L) + '\n')
    print('wrote', os.path.normpath(OUT), len(BASE_NAMES), 'base cries,', len(JINGLES), 'jingles')


if __name__ == '__main__':
    main()
