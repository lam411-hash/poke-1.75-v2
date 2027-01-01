#include "save.h"
#include "party.h"
#include <Arduino.h>
#include <Preferences.h>
#include <string.h>

// Every key the firmware persists. Adding one here is the whole job of adding
// it to the backup; save_test fails if a key exists in NVS and not in this list.
#define BOX_KEY "bxall"
static_assert(BOX_BLOB_MAX + 8192 <= SAVE_MAX_BYTES && BOX_BLOB_MAX < 65536, "a full box must fit in a backup");
static bool isBoxKey(const char *k) { return !strcmp(k, BOX_KEY); }

const SaveField SAVE_FIELDS[] = {
  // the creature
  { "init", SK_BOOL },  { "full", SK_U8 },    { "joy", SK_U8 },
  { "ene", SK_U8 },     { "hyg", SK_U8 },     { "poop", SK_U8 },
  { "wgt", SK_U8 },     { "age", SK_U32 },    { "dexn", SK_I16 },
  { "eggT2", SK_I16 },  { "crack", SK_U8 },   { "mist", SK_U8 },
  { "sleep", SK_BOOL }, { "lend", SK_U8 },    { "seen", SK_U32 },
  { "bond", SK_U8 },    { "nick", SK_STR },   { "froz", SK_BOOL },
  // individual values and training
  { "ivat", SK_U8 },    { "ivdf", SK_U8 },    { "ivsp", SK_U8 },
  { "ivhp", SK_U8 },    { "tatk", SK_U8 },    { "tdef", SK_U8 },
  { "tspe", SK_U8 },
  // moves
  { "mvs", SK_BYTES },  { "mvlv", SK_U8 }, { "mvq", SK_BYTES },
  // flags
  { "bk", SK_BOOL },    { "shy", SK_BOOL },   { "eshy", SK_BOOL },
  { "stpk", SK_BOOL },  { "evop", SK_U8 },    { "slpa", SK_U8 },    { "rtpn", SK_BOOL },
  // the player: outlives every creature, which is exactly why it must be here
  { "tnam", SK_STR },   { "onam", SK_STR },
     { "avtr", SK_U8 },    { "badg", SK_U16 },
  { "reg", SK_U8 },     { "eggR", SK_BYTES },
  { "badgX", SK_BYTES },{ "badhX", SK_BYTES },
  { "badh", SK_U16 },   { "dexreg", SK_BYTES }, { "dexsh", SK_BYTES },
  { "strk", SK_U16 },   { "bstrk", SK_U16 },  { "cday", SK_U32 },
  { "stps", SK_U32 },   { "sday", SK_U32 },   { "sth7", SK_BYTES }, { "sthd", SK_U32 }, { "stpT", SK_U32 }, { "stpM", SK_U8 }, { "stpc", SK_U8 }, { "wbal", SK_BYTES }, { "wchg", SK_U8 }, { "wstp", SK_U16 }, { "wfre", SK_U32 }, { "wkit", SK_U8 }, { "tpn", SK_U8 }, { "tpd", SK_U32 }, { "tpt", SK_U8 }, { "tpf", SK_I16 }, { "tpc", SK_U8 }, { "hpp", SK_U8 }, { "scr", SK_U8 }, { "skn", SK_U8 }, { "skd", SK_U32 }, { "phpp", SK_BYTES }, { "phbx", SK_BYTES },
  { "medal", SK_U16 },  { "tmedal", SK_U16 }, { "mstone", SK_U16 },
  { "ghi", SK_U16 },    { "shi", SK_U16 },    { "qhi", SK_U16 },
  // Fun Pack: the extra minigames' records and the statuses
  { "tkt", SK_U16 },    { "tkd", SK_U32 },    { "tkn", SK_U8 },     { "wkhi", SK_BYTES },
  { "wkid", SK_U32 },
  { "mnhi", SK_BYTES }, { "sick", SK_U8 },    { "sdose", SK_U8 },
  { "sdmin", SK_U32 },  { "stick", SK_U16 },  { "ovf", SK_U8 },
  { "dirt", SK_U8 },    { "lon", SK_BOOL },   { "lont", SK_U8 },
  { "grmp", SK_BOOL },  { "bord", SK_U16 },
  // coins and daily missions
  { "coin", SK_U32 },  { "cntd", SK_U16 },  { "cnday", SK_U32 },
  { "stck", SK_U8 },   { "msprg", SK_BYTES }, { "msdon", SK_U8 }, { "mskd", SK_BYTES }, { "mskdy", SK_U32 },
  { "bedd", SK_U32 },
  // hats
  { "hats", SK_U16 },   { "hton", SK_I8 },    { "htdx", SK_I8 },
  { "htdy", SK_I8 },    { "htdex", SK_I16 },
  // toys and decorations
  { "deco", SK_U16 },   { "dslL", SK_I8 },    { "dslR", SK_I8 },
  { "food", SK_BYTES },
  { "soap", SK_U8 },    { "brsh", SK_BOOL },  { "napd", SK_U32 },
  // places, the garden, seasonal gifts
  { "pkday", SK_U32 },  { "pkfnd", SK_U8 },   { "ctday", SK_U32 },
  { "seed", SK_U8 },    { "plant", SK_U32 },  { "gift", SK_U32 },
  // capsules, scenery, trophies, teeth, study, quiz, parent limits
  { "capd", SK_U32 },   { "capn", SK_U8 },    { "scnO", SK_U8 },    { "scnX", SK_U32 },   { "roff", SK_U16 },    { "scnP", SK_I8 },
  { "tly", SK_BYTES },  { "cnern", SK_U32 },  { "trph", SK_U16 },   { "trphX", SK_U16 },
  { "tthd", SK_U32 },   { "tthn", SK_U8 },    { "stdd", SK_U32 },   { "stdn", SK_U8 },
  { "qzhi", SK_U8 },    { "pbed", SK_U8 },    { "pgam", SK_U8 },    { "gmtd", SK_U8 },
  // adventures, fishing, alarm, chores, piggy bank, diary
  { "advR", SK_U8 },    { "advN", SK_U8 },    { "advS", SK_U32 },   { "gymS", SK_U16 },   { "gymV", SK_U8 },    { "gymW", SK_U32 },
  // Settings > Walking and the finds on the way (absent in an older backup: defaults)
  { "gymP", SK_U8 },    { "wldP", SK_U8 },    { "gymWk", SK_BOOL }, { "fndB", SK_U16 },
  { "fndD", SK_U32 },   { "fndN", SK_U8 },    { "ptn", SK_BYTES },
    { "fshd", SK_U32 },
  { "fshn", SK_U8 },    { "alOn", SK_BOOL },  { "alH", SK_U8 },     { "alM", SK_U8 },
  { "alD", SK_U32 },    { "brD", SK_U32 },    { "chrD", SK_U32 },   { "chrB", SK_U8 },
  { "pig", SK_U32 },    { "pigD", SK_U32 },   { "diary", SK_BYTES },{ "dcb", SK_U32 },
  // more hats, the room
  { "hatsX", SK_U16 },  { "furn", SK_U16 },   { "fwL", SK_I8 },     { "fwR", SK_I8 },
  { "fbL", SK_I8 },     { "fbR", SK_I8 },     { "frug", SK_BOOL },  { "fpap", SK_I8 },
  // wishes, moods, birthdays, events
  { "wsK", SK_U8 },     { "wsA", SK_U8 },     { "wsU", SK_U32 },    { "wsN", SK_U32 },
  { "wsD", SK_U32 },    { "wsC", SK_U8 },     { "lcare", SK_U32 },  { "born", SK_U32 },
  { "bday", SK_U32 },   { "egd", SK_U32 },    { "egn", SK_U8 },     { "fest", SK_U32 },
  // the wardrobe
  { "accO", SK_U16 },   { "acF", SK_I8 },     { "acN", SK_I8 },     { "acB", SK_I8 },
  // town life
  { "shd", SK_U32 },    { "shn", SK_U8 },     { "csd", SK_U32 },    { "lbd", SK_U32 },
  { "lbn", SK_U8 },     { "msd", SK_U32 },    { "msn", SK_U8 },     { "ctw", SK_U32 },
  { "rib", SK_BYTES },  { "jbk", SK_U8 },     { "jbu", SK_U32 },    { "jbd", SK_U32 },
  { "mld", SK_U32 },    { "mlk", SK_U8 },     { "mlr", SK_BOOL },
  // story quests
  { "qwk", SK_U32 },    { "qst", SK_U8 },     { "qsd", SK_U32 },   { "qver", SK_U8 },
  // the Nursery
  { "nurs", SK_BYTES }, { "eggB", SK_BOOL },
  // the banked creatures
  { "party", SK_BYTES }, { "box", SK_BYTES },
  // the whole box (party.h). Not read from NVS: boxStoreRead/Write know where it lives. "box", "phbx"
  // and "pxb" stay listed so a backup from before it can still be restored.
  { BOX_KEY, SK_BYTES },
  // settings, so a restored device plays the way it did
  { "lang", SK_U8 },    { "snd", SK_BOOL },   { "vol", SK_U8 },
  { "vol2", SK_U8 },
  { "bri", SK_U8 }, { "h24", SK_U8 }, { "twk", SK_U8 }, { "dzs", SK_U8 }, { "cpc", SK_U8 }, { "evq", SK_U8 }, { "tbst", SK_BYTES }, { "tmg", SK_U16 }, { "tms", SK_U16 }, { "tmb", SK_U16 }, { "tgd", SK_U32 }, { "sos", SK_U8 }, { "bsm", SK_U8 }, { "pxp", SK_BYTES }, { "pxb", SK_BYTES }, { "mgs", SK_U8 }, { "mgd", SK_U8 }, { "mgn", SK_U16 }, { "mgu", SK_U32 }, { "mgx", SK_BYTES }, { "mnd", SK_U32 }, { "mnn", SK_U8 }, { "msh", SK_U8 }, { "mnf", SK_U16 }, { "frt", SK_BYTES },
  // one-a-day mode
  { "ddn", SK_STR }, { "ddm", SK_STR },     // the boot-screen dedication
  { "gmod", SK_U8 }, { "dlen", SK_U8 }, { "dday", SK_U32 }, { "devo", SK_U8 }, { "lvlb", SK_U16 },
  // this board's own bookkeeping: listed so the table stays complete, but never
  // carried in a backup (see isLocalKey)
  { SAVE_CUT_KEY, SK_BOOL }, { SAVE_RECOVERED_KEY, SK_U16 },
};
const uint16_t SAVE_FIELD_COUNT = sizeof(SAVE_FIELDS) / sizeof(SAVE_FIELDS[0]);

#define MAX_VAL 768        // the largest NVS value; the box (BOX_KEY) has its own limit

static bool isLocalKey(const char *k) {
  return !strcmp(k, SAVE_CUT_KEY) || !strcmp(k, SAVE_RECOVERED_KEY);
}

static uint16_t crc16(const uint8_t *p, size_t n) {
  uint16_t c = 0xFFFF;
  for (size_t i = 0; i < n; i++) {
    c ^= (uint16_t)p[i] << 8;
    for (int b = 0; b < 8; b++) c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021)
                                                : (uint16_t)(c << 1);
  }
  return c;
}

static uint8_t widthOf(uint8_t kind) {
  switch (kind) {
    case SK_U8: case SK_I8: case SK_BOOL: return 1;
    case SK_U16: case SK_I16: return 2;
    case SK_U32: return 4;
    default: return 0;               // variable
  }
}

// Reads one field out of NVS. Returns its length, or -1 if the key is absent --
// absent is normal (a fresh save has no party) and is simply left out.
static int readField(Preferences &p, const SaveField &f, uint8_t *val) {
  if (!p.isKey(f.key)) return -1;
  switch (f.kind) {
    case SK_U8:   val[0] = p.getUChar(f.key, 0); return 1;
    case SK_I8:   val[0] = (uint8_t)p.getChar(f.key, 0); return 1;
    case SK_BOOL: val[0] = p.getBool(f.key, false) ? 1 : 0; return 1;
    case SK_U16: { uint16_t v = p.getUShort(f.key, 0); memcpy(val, &v, 2); return 2; }
    case SK_I16: { int16_t v = p.getShort(f.key, 0); memcpy(val, &v, 2); return 2; }
    case SK_U32: { uint32_t v = p.getUInt(f.key, 0); memcpy(val, &v, 4); return 4; }
    case SK_BYTES: {
      size_t n = p.getBytesLength(f.key);
      if (n > MAX_VAL) return -1;
      p.getBytes(f.key, val, n);
      return (int)n;
    }
    case SK_STR: {
      char tmp[64] = {0};
      p.getString(f.key, tmp, sizeof(tmp));
      size_t n = strlen(tmp);
      memcpy(val, tmp, n);
      return (int)n;
    }
  }
  return -1;
}

static bool writeField(Preferences &p, const SaveField &f,
                       const uint8_t *val, uint16_t n) {
  switch (f.kind) {
    case SK_U8:   return n != 1 || p.putUChar(f.key, val[0]);
    case SK_I8:   return n != 1 || p.putChar(f.key, (int8_t)val[0]);
    case SK_BOOL: return n != 1 || p.putBool(f.key, val[0] != 0);
    case SK_U16:  if (n == 2) { uint16_t v; memcpy(&v, val, 2); return p.putUShort(f.key, v); } return true;
    case SK_I16:  if (n == 2) { int16_t v; memcpy(&v, val, 2); return p.putShort(f.key, v); } return true;
    case SK_U32:  if (n == 4) { uint32_t v; memcpy(&v, val, 4); return p.putUInt(f.key, v); } return true;
    case SK_BYTES: return !n || p.putBytes(f.key, val, n);
    case SK_STR: {
      char tmp[64] = {0};
      if (n >= sizeof(tmp)) return true;
      memcpy(tmp, val, n);
      tmp[n] = 0;
      return p.putString(f.key, tmp) || !tmp[0];   // an empty string writes 0 bytes
    }
  }
  return true;
}

size_t saveExportSize() {
  size_t n = SAVE_HDR + 2;
  for (uint16_t i = 0; i < SAVE_FIELD_COUNT; i++)
    n += 1 + strlen(SAVE_FIELDS[i].key) + 1 + 2 + MAX_VAL / 16;
  return n + 1024 + BOX_BLOB_MAX;    // the two big blobs and a full box
}

size_t saveExport(uint8_t *out, size_t cap) {
  if (cap < SAVE_HDR + 2) return 0;
  Preferences p;
  p.begin("tamapoke", true);
  size_t at = SAVE_HDR;
  uint16_t count = 0;
  uint8_t val[MAX_VAL];
  for (uint16_t i = 0; i < SAVE_FIELD_COUNT; i++) {
    const SaveField &f = SAVE_FIELDS[i];
    if (isLocalKey(f.key)) continue;
    uint8_t *big = nullptr;
    int n;
    if (isBoxKey(f.key)) {
      big = (uint8_t *)malloc(BOX_BLOB_MAX);
      if (!big) { p.end(); return 0; }   // a backup without the box would be a lie
      n = (int)boxStoreRead(big, BOX_BLOB_MAX);
      if (!n) { free(big); continue; }
    } else {
      n = readField(p, f, val);
    }
    if (n < 0) continue;             // absent: nothing to back up
    size_t klen = strlen(f.key);
    if (klen > 15) continue;         // NVS keys cannot be longer anyway
    if (at + 1 + klen + 1 + 2 + (size_t)n + 2 > cap) { free(big); p.end(); return 0; }
    out[at++] = (uint8_t)klen;
    memcpy(out + at, f.key, klen); at += klen;
    out[at++] = f.kind;
    out[at++] = (uint8_t)(n & 0xFF);
    out[at++] = (uint8_t)(n >> 8);
    memcpy(out + at, big ? big : val, (size_t)n); at += (size_t)n;
    free(big);
    count++;
  }
  p.end();
  out[0] = SAVE_MAGIC0; out[1] = SAVE_MAGIC1;
  out[2] = SAVE_MAGIC2; out[3] = SAVE_MAGIC3;
  out[4] = SAVE_VERSION;
  out[5] = (uint8_t)(count & 0xFF);
  out[6] = (uint8_t)(count >> 8);
  out[7] = 0;
  uint16_t c = crc16(out, at);
  out[at++] = (uint8_t)(c & 0xFF);
  out[at++] = (uint8_t)(c >> 8);
  return at;
}

// Looks a key up in the table. An unknown key is skipped rather than trusted:
// the kind on the wire decides nothing, the table does.
static const SaveField *fieldFor(const char *key, uint8_t kind) {
  for (uint16_t i = 0; i < SAVE_FIELD_COUNT; i++)
    if (SAVE_FIELDS[i].kind == kind && !strcmp(SAVE_FIELDS[i].key, key))
      return &SAVE_FIELDS[i];
  return nullptr;
}

// PASS ONE of a restore, and all of what checking a copy needs: proves the whole
// blob parses without touching anything.
static bool blobValid(const uint8_t *in, size_t n) {
  if (n < SAVE_HDR + 2) return false;
  if (in[0] != SAVE_MAGIC0 || in[1] != SAVE_MAGIC1 ||
      in[2] != SAVE_MAGIC2 || in[3] != SAVE_MAGIC3) return false;
  if (in[4] != SAVE_VERSION) return false;
  uint16_t count = (uint16_t)in[5] | ((uint16_t)in[6] << 8);
  uint16_t want = (uint16_t)in[n - 2] | ((uint16_t)in[n - 1] << 8);
  if (crc16(in, n - 2) != want) return false;

  // Walk the whole thing and prove it parses. Nothing is written yet -- a restore
  // that fell over halfway would leave a save that is neither the old one nor the
  // new one, which is the one outcome worse than no backup.
  size_t at = SAVE_HDR;
  uint16_t seen = 0;
  while (at + 4 <= n - 2) {
    uint8_t klen = in[at];
    if (!klen || klen > 15 || at + 1 + klen + 3 > n - 2) return false;
    size_t vat = at + 1 + klen;
    uint8_t kind = in[vat];
    uint16_t vlen = (uint16_t)in[vat + 1] | ((uint16_t)in[vat + 2] << 8);
    const bool isBox = klen == strlen(BOX_KEY) && !memcmp(in + at + 1, BOX_KEY, klen);
    if (vlen > (isBox ? BOX_BLOB_MAX : MAX_VAL)) return false;
    if (vat + 3 + vlen > n - 2) return false;
    uint8_t w = widthOf(kind);
    if (w && vlen != w) return false;          // a scalar of the wrong width
    at = vat + 3 + vlen;
    seen++;
  }
  return at == n - 2 && seen == count;
}

// Finds a key in a blob already proved valid. Null if it is not there.
static const uint8_t *blobFind(const uint8_t *in, size_t n, const char *key, uint16_t *vlen) {
  size_t klen = strlen(key), at = SAVE_HDR;
  while (at + 4 <= n - 2) {
    uint8_t kl = in[at];
    size_t vat = at + 1 + kl;
    uint16_t len = (uint16_t)in[vat + 1] | ((uint16_t)in[vat + 2] << 8);
    if (kl == klen && !memcmp(in + at + 1, key, kl)) { *vlen = len; return in + vat + 3; }
    at = vat + 3 + len;
  }
  return nullptr;
}

// NVS keeps entries of 32 bytes: one for a number, and a header plus the data for
// a string or a blob.
uint16_t saveImportEntries(const uint8_t *in, size_t n) {
  uint32_t need = 8;                       // the cut flag and a little slack
  size_t at = SAVE_HDR;
  while (at + 4 <= n - 2) {
    uint8_t klen = in[at];
    size_t vat = at + 1 + klen;
    uint8_t kind = in[vat];
    uint16_t vlen = (uint16_t)in[vat + 1] | ((uint16_t)in[vat + 2] << 8);
    char key[16] = {0};
    memcpy(key, in + at + 1, klen < 15 ? klen : 15);
    if (!isBoxKey(key))
      need += (kind == SK_BYTES || kind == SK_STR) ? 2 + (vlen + 31) / 32 : 1;
    at = vat + 3 + vlen;
  }
  return need > 0xFFFF ? 0xFFFF : (uint16_t)need;
}

// How many entries a restore ADDS on top of what the board already holds. A key that is already there is
// rewritten in place (the new item is written, the old one is marked erased and its space comes back when the page is
// tidied: that is what the page NVS keeps back is for), so only the growth costs room. Counting every key as new
// refused a restore over a board with the same save on it, which is the normal case after a reinstall.
static uint16_t importGrowth(const uint8_t *in, size_t n) {
  Preferences p;
  p.begin("tamapoke", true);
  uint32_t need = 8;                       // the cut flag and a little slack
  size_t at = SAVE_HDR;
  while (at + 4 <= n - 2) {
    uint8_t klen = in[at];
    size_t vat = at + 1 + klen;
    uint8_t kind = in[vat];
    uint16_t vlen = (uint16_t)in[vat + 1] | ((uint16_t)in[vat + 2] << 8);
    char key[16] = {0};
    memcpy(key, in + at + 1, klen < 15 ? klen : 15);
    at = vat + 3 + vlen;
    if (isBoxKey(key)) continue;
    const bool wide = kind == SK_BYTES || kind == SK_STR;
    const uint32_t want = wide ? 2 + (vlen + 31) / 32 : 1;
    uint32_t have = 0;
    if (p.isKey(key)) {
      if (kind == SK_BYTES) have = 2 + (p.getBytesLength(key) + 31) / 32;
      else if (kind == SK_STR) { char tmp[64] = {0}; p.getString(key, tmp, sizeof(tmp)); have = 2 + (strlen(tmp) + 31) / 32; }
      else have = 1;
    }
    if (want > have) need += want - have;
  }
  p.end();
  return need > 0xFFFF ? 0xFFFF : (uint16_t)need;
}

bool saveImport(const uint8_t *in, size_t n, bool *noSpace, int32_t room) {
  if (noSpace) *noSpace = false;
  if (!blobValid(in, n)) return false;
  // Room first: what a full area drops, it drops without a word. Keys being
  // replaced free their old entries only after the new ones are written.
  if (room >= 0 && importGrowth(in, n) > room) {
    if (noSpace) *noSpace = true;
    return false;
  }

  // PASS TWO: it parses, so commit. The flag goes up first and comes down last:
  // a cut anywhere in here is seen at the next boot and the restore runs again.
  // Nothing is cleared first, because a cut just after a clear would be an empty
  // board with no flag left to say so; what the blob lacks is removed at the end.
  Preferences p;
  p.begin("tamapoke", false);
  p.putBool(SAVE_CUT_KEY, true);
  // The box first: if it cannot be written, nothing else has changed yet. A backup from before the big
  // box has none, and brings its 18 slots in "box", which Party::begin() moves over.
  uint16_t boxLen = 0;
  const uint8_t *boxv = blobFind(in, n, BOX_KEY, &boxLen);
  if (boxv && boxLen) {
    if (!boxStoreWrite(boxv, boxLen)) { p.putBool(SAVE_CUT_KEY, false); p.end(); return false; }
  } else {
    boxStoreClear();
  }
  uint16_t failed = 0;
  size_t at = SAVE_HDR;
  while (at + 4 <= n - 2) {
    uint8_t klen = in[at];
    char key[16] = {0};
    memcpy(key, in + at + 1, klen);
    size_t vat = at + 1 + klen;
    uint8_t kind = in[vat];
    uint16_t vlen = (uint16_t)in[vat + 1] | ((uint16_t)in[vat + 2] << 8);
    const SaveField *f = fieldFor(key, kind);
    if (f && !isLocalKey(key) && !isBoxKey(key) && !writeField(p, *f, in + vat + 3, vlen)) failed++;
    at = vat + 3 + vlen;
  }
  // Keys the backup does not contain must not survive from whatever save happened
  // to be on the device. An empty blob counts as absent: writeField cannot store one.
  for (uint16_t i = 0; i < SAVE_FIELD_COUNT; i++) {
    const SaveField &f = SAVE_FIELDS[i];
    if (isLocalKey(f.key) || isBoxKey(f.key) || !p.isKey(f.key)) continue;
    uint16_t vlen = 0;
    if (!blobFind(in, n, f.key, &vlen) || (f.kind == SK_BYTES && !vlen)) p.remove(f.key);
  }
  p.putBool(SAVE_CUT_KEY, false);
  p.end();
  if (failed && noSpace) *noSpace = true;
  return !failed;
}

// ---------- surviving a power cut ----------

bool saveWasCut() {
  Preferences p;
  p.begin("tamapoke", true);
  bool cut = p.getBool(SAVE_CUT_KEY, false);
  p.end();
  return cut;
}

void saveCutClear() {
  Preferences p;
  p.begin("tamapoke", false);
  p.putBool(SAVE_CUT_KEY, false);
  p.end();
}

uint16_t saveRecoveredCount() {
  Preferences p;
  p.begin("tamapoke", true);
  uint16_t c = p.getUShort(SAVE_RECOVERED_KEY, 0);
  p.end();
  return c;
}

size_t saveCopyPack(uint8_t *out, size_t cap, uint32_t seq) {
  if (cap <= SAVE_COPY_HDR) return 0;
  size_t n = saveExport(out + SAVE_COPY_HDR, cap - SAVE_COPY_HDR);
  if (!n) return 0;
  memcpy(out, &seq, SAVE_COPY_HDR);
  return n + SAVE_COPY_HDR;
}

bool saveCopyValid(const uint8_t *in, size_t n, uint32_t *seq) {
  if (!in || n <= SAVE_COPY_HDR || !blobValid(in + SAVE_COPY_HDR, n - SAVE_COPY_HDR)) return false;
  if (seq) memcpy(seq, in, SAVE_COPY_HDR);
  return true;
}

int8_t saveCopyNewest(const uint8_t *a, size_t an, const uint8_t *b, size_t bn, uint32_t *seq) {
  uint32_t sa = 0, sb = 0;
  bool va = saveCopyValid(a, an, &sa), vb = saveCopyValid(b, bn, &sb);
  if (!va && !vb) return -1;
  int8_t pick = (va && (!vb || sa >= sb)) ? 0 : 1;
  if (seq) *seq = pick ? sb : sa;
  return pick;
}

bool saveCopyRestore(const uint8_t *a, size_t an, const uint8_t *b, size_t bn) {
  int8_t w = saveCopyNewest(a, an, b, bn, nullptr);
  if (w < 0) return false;
  const uint8_t *blob = (w ? b : a) + SAVE_COPY_HDR;
  size_t n = (w ? bn : an) - SAVE_COPY_HDR;

  Preferences p;
  p.begin("tamapoke", true);
  uint32_t liveSeen = p.getUInt("seen", 0);
  uint16_t rescues = p.getUShort(SAVE_RECOVERED_KEY, 0);
  p.end();
  uint32_t copySeen = 0;
  uint16_t vlen = 0;
  const uint8_t *v = blobFind(blob, n, "seen", &vlen);
  if (v && vlen == 4) memcpy(&copySeen, v, 4);
  if (liveSeen && copySeen + SAVE_COPY_MAX_AGE < liveSeen) return false;

  if (!saveImport(blob, n)) return false;
  Preferences w2;
  w2.begin("tamapoke", false);
  w2.putUShort(SAVE_RECOVERED_KEY, (uint16_t)(rescues + 1));
  w2.end();
  return true;
}
