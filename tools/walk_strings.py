#!/usr/bin/env python3
"""Puts the Settings > Walking strings into i18n.h / i18n.cpp if they are missing.

This repo's own strings, kept as DATA rather than as a diff, so that an upstream
update that appends strings of its own (which it does nearly every release) can be
taken whole and these re-appended after it -- instead of the two sets of appends
colliding at the end of every language row. Idempotent: run it as often as you
like. Used by tools/sync_upstream.sh; run tools/gen_cjk.py after it.

The table is positional: the ids go at the END of the StrId enum and the strings
at the END of every row, in the same order, so they line up by index.
"""
import re, sys, os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
IDS = ["S_WALK_TITLE", "S_WALK_GYM", "S_WALK_WEEK", "S_PRESET_HALF", "S_PRESET_QUARTER",
       "S_PRESET_NONE", "S_WALK_GYM_FMT", "S_WALK_GRASS_FMT", "S_WALK_GRASS_FREE", "S_WALK_FINDS_FMT"]
TEXT = {
 'ES': ["PASEOS","Pasos al gimnasio","Una medalla por semana","Mitad","Cuarto","Ninguno","Siguiente lider: %u pasos","Hierba alta: 1 cada %u pasos","Hierba alta: siempre abierta","Hallazgos de hoy: %u/%u"],
 'EN': ["WALKING","Gym steps","A badge a week","Half","Quarter","None","Next leader: %u steps","Tall Grass: 1 per %u steps","Tall Grass: always open","Found on walks today: %u/%u"],
 'FR': ["MARCHE","Pas vers l'arene","Un badge par semaine","Moitie","Quart","Aucun","Prochain champion : %u pas","Hautes herbes : 1 tous les %u pas","Hautes herbes : toujours ouvertes","Trouvailles du jour : %u/%u"],
 'DE': ["LAUFEN","Schritte zur Arena","Ein Orden pro Woche","Halb","Viertel","Keine","Naechster Leiter: %u Schritte","Hohes Gras: 1 alle %u Schritte","Hohes Gras: immer offen","Heute gefunden: %u/%u"],
 'IT': ["CAMMINATA","Passi alla palestra","Una medaglia a settimana","Meta","Quarto","Nessuno","Prossimo capopalestra: %u passi","Erba alta: 1 ogni %u passi","Erba alta: sempre aperta","Trovati oggi: %u/%u"],
 'PT': ["CAMINHADA","Passos ao ginasio","Uma insignia por semana","Metade","Quarto","Nenhum","Proximo lider: %u passos","Mato alto: 1 a cada %u passos","Mato alto: sempre aberto","Achados hoje: %u/%u"],
 'ZH': ["散步","道馆步数","每周一枚徽章","一半","四分之一","无","下一位馆主: %u步","草丛: 每%u步一次","草丛: 随时开放","今天散步找到: %u/%u"],
 'KO': ["걷기","체육관 걸음","주에 배지 하나","절반","4분의 1","없음","다음 관장: %u걸음","풀숲: %u걸음마다 1번","풀숲: 항상 열림","오늘 산책 발견: %u/%u"],
}

def main():
    hp, cp = os.path.join(ROOT, 'i18n.h'), os.path.join(ROOT, 'i18n.cpp')
    h = open(hp, encoding='utf-8').read()
    c = open(cp, encoding='utf-8').read()
    have_h, have_c = IDS[0] in h, '"' + TEXT['EN'][0] + '", "' + TEXT['EN'][1] + '"' in c
    if have_h and have_c:
        print('walk strings: already present'); return 0
    if have_h != have_c:
        sys.exit('walk strings: present in one of i18n.h / i18n.cpp but not the other -- fix by hand')
    # i18n.h: before STR_COUNT, the enum's end
    m = re.search(r'\n(\s*)STR_COUNT\b', h)
    if not m: sys.exit('walk strings: no STR_COUNT in i18n.h')
    h = h[:m.start()] + '\n  // Settings > Walking (tools/walk_strings.py)\n  ' + ', '.join(IDS) + ',' + h[m.start():]
    # i18n.cpp: at the end of every language row
    L = c.split('\n')
    start = next(i for i, l in enumerate(L) if 'STRINGS[LANG_COUNT][STR_COUNT]' in l)
    end = next(i for i in range(start, len(L)) if L[i].strip() == '};')
    bounds = [i for i in range(start, end) if re.match(r'\s*// -+ [A-Z]{2}\b', L[i])]
    order = [re.search(r'-+ ([A-Z]{2})', L[b]).group(1) for b in bounds]
    if sorted(order) != sorted(TEXT):
        sys.exit('walk strings: expected the rows %s, found %s' % (sorted(TEXT), order))
    ends = bounds[1:] + [end]
    esc = lambda t: '"' + t.replace('\\', '\\\\').replace('"', '\\"') + '"'
    for k in reversed(range(len(bounds))):
        j = ends[k] - 1
        while '},' not in L[j]: j -= 1
        pos = L[j].rindex('},')
        ins = '    // Settings > Walking (tools/walk_strings.py)\n    ' + ', '.join(esc(t) for t in TEXT[order[k]]) + ', '
        L[j] = L[j][:pos] + '\n' + ins + L[j][pos:]
    open(hp, 'w', encoding='utf-8').write(h)
    open(cp, 'w', encoding='utf-8').write('\n'.join(L))
    print('walk strings: added to i18n.h and all %d rows of i18n.cpp' % len(order))
    return 0

if __name__ == '__main__':
    sys.exit(main())
