#pragma once
#include <string.h>
#include <Arduino.h>
#include "dex.h"
#include "noart.h"
#include "scenery.h"

// TPK1 animated sprite (legacy format, fallback path). The project uses
// PMD/TPK2 (PmdMon) for everything; this path stays inactive if there is no NNN.bin on the SD.
// The indexed data lives in PSRAM; the palette is RGB565.
struct SdMon {
  bool loaded = false;
  uint16_t w = 0, h = 0, frames = 0, frameMs = 100;
  uint8_t scale = 2;       // integer zoom factor when drawing
  uint16_t palCount = 0;
  uint16_t pal[256];
  uint8_t *data = nullptr;  // frames * w * h indices (0xFF = transparent)

  bool load(int16_t dexNum, bool shiny = false);
  void unload();
};

// A painted picture for the main screen, on the card: the ten spooky sceneries
// (/mons/scnNN.bin) and the habitats of the Default background (/mons/habNN.bin,
// habitats.h). "TSCN", u16 w, u16 h, u16 runs, runs x { u16 y, u16 x, u16 n, u8 group,
// u8 0 } (pixels that are lamps, so they can flicker), then w*h RGB565 pixels.
struct SceneRun { uint16_t y, x, n; uint8_t group, pad; };
// The picture numbers: 0..9 the spooky sceneries (scn00..09), 10..45 the habitats (hab00..35), and 46..47
// the Christmas sceneries, which are scn10 and scn11 on the card.
#define PIC_HAB_FIRST 10
#define PIC_HAB_END 46
#define PIC_XMAS 46
// 48..54: the seven drawn biomes painted as pictures (/mons/bio0.bin .. bio6.bin, tools/make_biome_pictures.py), one
// per Biome in the enum's order. They stand in for the drawn scenery when the card has them, daylight dimmed at night.
#define PIC_BIO_FIRST 48
#define PIC_BIO_COUNT 7
static inline bool picIsBiome(uint8_t k) { return k >= PIC_BIO_FIRST && k < PIC_BIO_FIRST + PIC_BIO_COUNT; }
static inline bool picIsHabitat(uint8_t k) { return k >= PIC_HAB_FIRST && k < PIC_HAB_END; }
static inline uint8_t picFile(uint8_t k) { return k < PIC_HAB_FIRST ? k : k < PIC_HAB_END ? (uint8_t)(k - PIC_HAB_FIRST) : (uint8_t)(10 + k - PIC_XMAS); }
static inline uint8_t picOfPainted(uint8_t p) { return p < 10 ? p : (uint8_t)(PIC_XMAS + p - 10); }   // painted scenery number -> picture
struct PaintedScene {
  int8_t id = -1;            // which one is loaded; -1 none
  int8_t missing = -1;       // looked for this one and it was not on the card
  bool night = false;        // a habitat loaded dimmed for the night
  uint16_t w = 0, h = 0, nRuns = 0;
  uint16_t *px = nullptr;    // PSRAM
  SceneRun *runs = nullptr;
  bool load(uint8_t k, bool atNight = false);   // a picture number, see picIsHabitat()
  void unload();
  void forget();             // new files may have arrived: look again
};

// actions of the PMD sprites (TPK2 format)
enum : uint8_t {
  PMD_IDLE = 0, PMD_WALKL, PMD_WALKR, PMD_SLEEP, PMD_EAT, PMD_HURT,
  PMD_ATTACK, PMD_POSE, PMD_HOP, PMD_NOD, PMD_BREATH, PMD_SIT,
  PMD_NACTS
};

struct PmdAct {
  uint8_t w = 0, h = 0, frames = 0;
  uint8_t base = 0;  // row+1 of the lowest pixel (anchor by the feet, not the canvas)
  uint16_t ms[24];
  const uint8_t *data = nullptr;  // frames * w * h in the blob
};

// multi-action PMD sprite loaded from the SD into PSRAM
struct PmdMon {
  bool loaded = false;
  // WHICH species is actually in here. It exists so a test can prove the file
  // that got opened matches the dex that was asked for: dexNum was a uint8_t,
  // so every species past 255 wrapped -- 258 MARSHTOMP loaded p002.bin and a
  // Hoenn creature appeared on screen as IVYSAUR.
  int16_t dex = 0;
  uint16_t palCount = 0;
  uint16_t pal[256];
  uint8_t *blob = nullptr;
  PmdAct acts[PMD_NACTS];

  // mega: the Mega form (/mons/mNNN.bin, mega.h); it has no shiny version and no fallback to the normal form
  bool load(int16_t dexNum, bool shiny = false, bool mega = false);
  void unload();
  bool has(uint8_t a) const { return loaded && a < PMD_NACTS && acts[a].frames > 0; }
};
bool megaArtOnCard(int16_t dex);   // is /mons/mNNN.bin there (a stone is only spent when it is)


// The photo album: up to ALBUM_MAX photos at half size (ALBUM_W x ALBUM_W RGB565)
// in /album on the SD card as BMPs a computer opens; the oldest non-favourite is
// overwritten first. The bookkeeping is album.h. "newest" counts from 0 = the newest.
#include "album.h"
bool albumSave(const uint16_t *fb466);       // downscales the screen and writes the next photo
uint8_t albumCount();
bool albumLoad(uint8_t newest, uint16_t *out);
uint16_t *albumBuffer();                     // room for one photo (PSRAM)
bool albumIsFav(uint8_t newest);
bool albumToggleFav(uint8_t newest);         // false: already ALBUM_FAV_MAX favourites
bool albumDelete(uint8_t newest);
uint8_t albumDeleteAllButFav();              // how many went
void albumMigrate();                         // at boot: old .raw photos become .bmp

// gallery thumbnails (the whole thumbs.bin in PSRAM)
// Both of these judge what comes off the card, so the ball and the emulator's
// stand-in share them and the tests exercise the real checks.
// A frame duration of 0 would freeze the animation.
inline uint16_t pmdFrameMs(uint16_t ms) { return ms ? ms : 100; }
// The picture for a dex number in a loaded thumbs.bin, or null if the file's table
// points outside it: a cut or damaged file must not read outside the buffer.
inline const uint8_t *thumbAt(const uint8_t *data, uint32_t size, uint16_t count, int16_t dex) {
  if (!data || dex < 1 || dex > count || 6UL + 4UL * count > size) return nullptr;
  uint32_t off;
  memcpy(&off, data + 6 + 4 * (dex - 1), 4);
  if (size < 3 || off > size - 3) return nullptr;              // w, h, colours
  uint32_t need = 3 + (uint32_t)data[off + 2] * 2 + (uint32_t)data[off] * data[off + 1];
  if (need > size || off > size - need) return nullptr;        // and the whole picture
  return data + off;
}

struct SdThumbs {
  uint32_t size = 0;      // bytes in data
  bool loaded = false;
  uint8_t *data = nullptr;
  uint16_t count = 0;
  bool load();
  const uint8_t *get(int16_t dex) const;  // blob: w,h,palCount,pal[],idx[]
};
extern SdThumbs thumbs;

// The region landscape behind the companion (scenery.h): the one image for the region and mood now
// showing, expanded to 466 x 312 in PSRAM. Loaded when the region or the mood changes; a file that
// is missing or bad is remembered, so a card without the scenery pack is asked once, not every frame.
struct SceneryBg {
  uint16_t *px = nullptr;
  int8_t region = -1, variant = -1;   // what px holds now
  uint32_t failMask = 0;              // bit region * 3 + variant: tried and not usable
  uint8_t spots[SCN_MAX_SPOTS * 2];   // where this picture can sparkle (x, y in the 233 x 156 picture)
  uint8_t nspots = 0;
  const uint16_t *get(uint8_t region, uint8_t variant);   // the image, or nullptr
  void forgetFailures() { failMask = 0; }                  // after the card changed (a pack was sent)
};
extern SceneryBg gScenery;

bool sdBegin();                 // mounts the SD (SDMMC 1-bit), true if there is a card
// The three species sdScanRegionArt() looks for to decide a region's pack is on
// the card. Inline and free of any SD dependency so the tests can check them --
// A PROBE MUST LAND ON A SPECIES THAT IS ACTUALLY PACKED. Alola's midpoint is
// 765 ORANGURU, which SpriteCollab has no sprite for, so p765.bin exists in no
// pack and the region reported NEEDS PACK however completely it was installed.
// i is 0..2: the first, middle and last packed species of the region.
static inline int16_t sdRegionProbe(uint8_t r, uint8_t i) {
  const RegionInfo &rg = REGIONS[r % REGION_COUNT];
  int16_t want = (i == 0) ? rg.lo : (i == 1) ? (int16_t)((rg.lo + rg.hi) / 2) : rg.hi;
  for (int16_t d = want; d <= rg.hi; d++) if (speciesHasArt(d)) return d;
  for (int16_t d = want; d >= rg.lo; d--) if (speciesHasArt(d)) return d;
  return want;                      // a region with no art at all cannot happen
}

// Narrows gRegionArt to the packs actually present. `verbose` logs one line per
// region, which is what the boot report wants; the runtime rescan passes false so
// its output cannot interleave with the PUT transfer protocol the host is parsing.
void sdScanRegionArt(bool verbose = true);
bool sdSerialCommand(const String &line);  // PUT/LS over USB; true if it handles it
// The safety copies of the save (phase 39): /save/safe0.tps and safe1.tps.
bool sdCopyWrite(uint8_t slot, const uint8_t *data, size_t n);
size_t sdCopyRead(uint8_t slot, uint8_t *out, size_t cap);   // 0 if absent or too big
void sdCopyClear();
// How full the save area is, in NVS entries. False if it cannot say.
bool nvsUsage(uint16_t *used, uint16_t *total);
extern bool sdReady;
extern bool sdDirty;  // true after receiving files: reload the sprite
// A region's pack can arrive AFTER the card was mounted -- the web installer
// streams it over PUT into the running firmware -- and gRegionArt was computed
// once in sdBegin(). Without this the region stayed locked reading NEEDS PACK
// until the board was rebooted, which looked exactly like the download failing.
// The main loop rescans when this is set; the transfer itself is never delayed.
extern bool sdArtDirty;
