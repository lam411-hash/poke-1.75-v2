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
       "S_PRESET_NONE", "S_WALK_GYM_FMT", "S_WALK_GRASS_FMT", "S_WALK_GRASS_FREE", "S_WALK_FINDS_FMT",
       "S_BALL_MASTER",
       "S_POTION", "S_POTION_SUPER", "S_POTION_HYPER", "S_BTL_ITEM", "S_BTL_POTIONS",
       "S_POTION_HEALED_FMT", "S_POTION_FULL_FMT", "S_POTION_FAINTED", "S_POTION_NONE", "S_USE_POTION_FMT",
       "S_BTL_BACK",
       "S_SWAP_ASK_FMT", "S_SWAP_WITH_FMT", "S_SWAP_TO_BOX"]   # APPEND ONLY: a missing tail is appended, so new strings go at the end
TEXT = {
 'ES': ["PASEOS","Pasos al gimnasio","Una medalla por semana","Mitad","Cuarto","Ninguno","Siguiente lider: %u pasos","Hierba alta: 1 cada %u pasos","Hierba alta: siempre abierta","Hallazgos de hoy: %u/%u","Master Ball","Pocion","Superpocion","Hiperpocion","OBJETO","POCIONES","%s recupero %u PS!","%s ya esta sano!","Debilitado: solo el Centro Pokemon","No tienes pociones","POCION x%u","ATRAS","Mover a %s:","CON %s","A LA CAJA"],
 'EN': ["WALKING","Gym steps","A badge a week","Half","Quarter","None","Next leader: %u steps","Tall Grass: 1 per %u steps","Tall Grass: always open","Found on walks today: %u/%u","Master Ball","Potion","Super Potion","Hyper Potion","ITEM","POTIONS","%s recovered %u HP!","%s is already healthy!","Fainted: only the Pokemon Center","No potions","POTION x%u","BACK","Swap %s:","WITH %s","TO THE BOX"],
 'FR': ["MARCHE","Pas vers l'arene","Un badge par semaine","Moitie","Quart","Aucun","Prochain champion : %u pas","Hautes herbes : 1 tous les %u pas","Hautes herbes : toujours ouvertes","Trouvailles du jour : %u/%u","Master Ball","Potion","Super Potion","Hyper Potion","OBJET","POTIONS","%s recupere %u PV !","%s est deja en forme !","K.O. : seul le Centre Pokemon","Pas de potions","POTION x%u","RETOUR","Echanger %s :","AVEC %s","DANS LA BOITE"],
 'DE': ["LAUFEN","Schritte zur Arena","Ein Orden pro Woche","Halb","Viertel","Keine","Naechster Leiter: %u Schritte","Hohes Gras: 1 alle %u Schritte","Hohes Gras: immer offen","Heute gefunden: %u/%u","Meisterball","Trank","Supertrank","Hypertrank","ITEM","TRAENKE","%s erhielt %u KP!","%s ist schon fit!","Besiegt: nur das Pokemon-Center","Keine Traenke","TRANK x%u","ZURUECK","%s tauschen:","MIT %s","IN DIE BOX"],
 'IT': ["CAMMINATA","Passi alla palestra","Una medaglia a settimana","Meta","Quarto","Nessuno","Prossimo capopalestra: %u passi","Erba alta: 1 ogni %u passi","Erba alta: sempre aperta","Trovati oggi: %u/%u","Master Ball","Pozione","Superpozione","Iperpozione","STRUMENTO","POZIONI","%s recupera %u PS!","%s sta gia bene!","Esausto: solo il Centro Pokemon","Niente pozioni","POZIONE x%u","INDIETRO","Scambia %s:","CON %s","NEL BOX"],
 'PT': ["CAMINHADA","Passos ao ginasio","Uma insignia por semana","Metade","Quarto","Nenhum","Proximo lider: %u passos","Mato alto: 1 a cada %u passos","Mato alto: sempre aberto","Achados hoje: %u/%u","Bola Mestra","Pocao","Super Pocao","Hiper Pocao","ITEM","POCOES","%s recuperou %u PS!","%s ja esta bem!","Desmaiado: so o Centro Pokemon","Sem pocoes","POCAO x%u","VOLTAR","Trocar %s:","COM %s","PARA A CAIXA"],
 'ZH': ["散步","道馆步数","每周一枚徽章","一半","四分之一","无","下一位馆主: %u步","草丛: 每%u步一次","草丛: 随时开放","今天散步找到: %u/%u","大师球","伤药","好伤药","厉害伤药","道具","伤药","%s恢复了%u HP!","%s已经很健康了!","已倒下: 只能去宝可梦中心","没有伤药","伤药 x%u","返回","交换%s:","和%s交换","放入盒子"],
 'KO': ["걷기","체육관 걸음","주에 배지 하나","절반","4분의 1","없음","다음 관장: %u걸음","풀숲: %u걸음마다 1번","풀숲: 항상 열림","오늘 산책 발견: %u/%u","마스터볼","상처약","좋은상처약","고급상처약","도구","상처약","%s의 HP가 %u 회복!","%s는 이미 건강해!","기절: 포켓몬센터에서만","상처약이 없어","상처약 x%u","뒤로","%s 교체:","%s와 교체","박스로"],
}

def main():
    hp, cp = os.path.join(ROOT, 'i18n.h'), os.path.join(ROOT, 'i18n.cpp')
    h = open(hp, encoding='utf-8').read()
    c = open(cp, encoding='utf-8').read()
    present = [bool(re.search(r'\b%s\b' % i, h)) for i in IDS]
    n = present.index(False) if False in present else len(IDS)   # how many are already in
    if any(present[n:]):
        sys.exit('walk strings: %s are in i18n.h but earlier ones are not -- fix by hand' % [i for i, p in zip(IDS, present) if p][n:])
    if n == len(IDS):
        print('walk strings: already present'); return 0
    ids, take = IDS[n:], slice(n, len(IDS))
    # i18n.h: before STR_COUNT, the enum's end
    m = re.search(r'\n(\s*)STR_COUNT\b', h)
    if not m: sys.exit('walk strings: no STR_COUNT in i18n.h')
    h = h[:m.start()] + '\n  // this repo\'s own strings (tools/walk_strings.py)\n  ' + ', '.join(ids) + ',' + h[m.start():]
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
        ins = '    // this repo\'s own strings (tools/walk_strings.py)\n    ' + ', '.join(esc(t) for t in TEXT[order[k]][take]) + ', '
        L[j] = L[j][:pos] + '\n' + ins + L[j][pos:]
    open(hp, 'w', encoding='utf-8').write(h)
    open(cp, 'w', encoding='utf-8').write('\n'.join(L))
    print('walk strings: added %s to i18n.h and all %d rows of i18n.cpp' % (ids, len(order)))
    return 0

if __name__ == '__main__':
    sys.exit(main())
