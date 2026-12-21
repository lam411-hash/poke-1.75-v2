#include "audio.h"
#include "gbsynth.h"
#include "cry.h"
#include "music.h"
#include "pin_config.h"
#include <Arduino.h>
#include <Wire.h>
#include <ESP_I2S.h>
#include <Preferences.h>

// ---------------------------------------------------------------------------
// TamaPoke audio: ES8311 codec (DAC -> PA amplifier -> speaker) over I2S.
// ES8311 init ported from Espressif's official driver (esp-bsp), pinned to
// MCLK=4.096MHz (256*fs), 16kHz, 16-bit, I2S slave. The effects are square
// tones (Game Boy style) synthesised in a separate task so as not to
// block the game loop.
// ---------------------------------------------------------------------------

#define ES8311_ADDR 0x18
#define SAMPLE_RATE 16000

static I2SClass i2s;

#ifdef TP_BOARD_146
// PCM5101: no amplifier-enable pin and no control bus; it mutes itself on digital silence.
static inline void ampSet(bool) {}
#else
static inline void ampSet(bool on) { digitalWrite(PA, on ? HIGH : LOW); }
#endif
static bool gReady = false;
static bool gOn = true;
static QueueHandle_t gQ = nullptr;
static QueueHandle_t gCryQ = nullptr;   // dex numbers; a cry needs 16 bits, an effect id does not

#ifndef TP_BOARD_146   // ES8311 only
// ---- codec I2C ----
static bool esW(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(ES8311_ADDR);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}
static uint8_t esR(uint8_t reg) {
  Wire.beginTransmission(ES8311_ADDR);
  Wire.write(reg);
  Wire.endTransmission(false);
  Wire.requestFrom(ES8311_ADDR, 1);
  return Wire.available() ? Wire.read() : 0;
}

// Init sequence VERIFIED ON THIS BOARD (PlaneRadar2.0 project, same
// Waveshare 1.75). Key: clock DERIVED FROM BCLK (reg01=0xBF, no external MCLK)
// and internal reference feeding the DAC (reg44=0x58); without those two the codec
// answered over I2C but no audio came out. 16kHz, 16-bit, I2S slave.
static bool es8311Init() {
  Wire.beginTransmission(ES8311_ADDR);
  if (Wire.endTransmission() != 0) return false;

  // open()
  esW(0x0D, 0xFA); esW(0x44, 0x08); esW(0x44, 0x08);  // power up + 1st-write quirk
  esW(0x01, 0x30); esW(0x02, 0x00); esW(0x03, 0x10); esW(0x16, 0x24);
  esW(0x04, 0x10); esW(0x05, 0x00); esW(0x0B, 0x00); esW(0x0C, 0x00);
  esW(0x10, 0x1F); esW(0x11, 0x7F);
  esW(0x00, 0x80); esW(0x00, 0x80);                   // reset clock, slave
  esW(0x01, 0xBF);                                    // clk src = BCLK (no external MCLK)
  { uint8_t r = esR(0x06); r &= ~0x20; esW(0x06, r); }  // SCLK not inverted
  esW(0x13, 0x10); esW(0x1B, 0x0A); esW(0x1C, 0x6A);
  esW(0x44, 0x58);                                    // internal reference -> feeds the DAC

  // config_sample(): BCLK*8 = DIG_MCLK
  esW(0x02, 0x18); esW(0x05, 0x00); esW(0x03, 0x10); esW(0x04, 0x20);
  { uint8_t r = esR(0x07); r &= 0xC0; esW(0x07, r); }
  esW(0x08, 0xFF);
  { uint8_t r = esR(0x06); r &= 0xE0; r |= 0x03; esW(0x06, r); }  // bclk_div=4

  // I2S 16-bit format
  esW(0x09, 0x0C); esW(0x0A, 0x0C);

  // start() DAC slave
  esW(0x00, 0x80); esW(0x01, 0xBF); esW(0x09, 0x0C); esW(0x0A, 0x0C);
  esW(0x17, 0xBF); esW(0x0E, 0x02); esW(0x12, 0x00); esW(0x14, 0x1A);
  esW(0x0D, 0x01); esW(0x15, 0x40); esW(0x37, 0x08); esW(0x45, 0x00);

  // volume + unmute
  esW(0x32, 0xBF);                                    // DAC volume ~0 dB
  { uint8_t r = esR(0x31); r &= 0x9F; esW(0x31, r); }  // unmute
  return true;
}
#endif  // !TP_BOARD_146

// ---- square-wave tone synthesiser ----
struct Note { uint16_t f, ms; };

static const Note N_TAP[]    = {{880, 35}};
static const Note N_EAT[]    = {{660, 45}, {0, 12}, {660, 45}};
static const Note N_PLAY[]   = {{784, 45}, {988, 60}};
static const Note N_HEART[]  = {{1047, 55}, {1319, 90}};
static const Note N_HATCH[]  = {{523, 80}, {659, 80}, {784, 110}, {1047, 170}};
static const Note N_EVOLVE[] = {{523, 80}, {659, 80}, {784, 80}, {1047, 90}, {1319, 230}};
static const Note N_MEDAL[]  = {{784, 70}, {0, 25}, {784, 70}, {0, 25}, {1047, 200}};
static const Note N_DENY[]   = {{300, 110}, {200, 170}};
static const Note N_BYE[]    = {{784, 150}, {659, 150}, {523, 280}};
static const Note N_LEVEL[]  = {{784, 70}, {1047, 130}};

struct SfxDef { const Note *n; uint8_t len; };
// battle cues, deliberately short: they land between turns, not over them
static const Note N_HIT[]    = { {180, 40}, {120, 50} };
static const Note N_BEAM[]   = { {880, 30}, {1180, 30}, {1560, 60} };
static const Note N_STATUS[] = { {440, 60}, {370, 60}, {330, 90} };
static const Note N_SUPER[]  = { {1200, 40}, {1600, 40}, {2000, 80} };
static const Note N_FAINT[]  = { {520, 90}, {400, 110}, {300, 140}, {200, 200} };
static const Note N_VICTORY[] = { {784, 120}, {784, 120}, {784, 120}, {1047, 320},
                                  {880, 140}, {1047, 420} };

// the frequencies are unused: the thunder is all noise, lower and quieter each step
static const Note N_THUNDER[] = { {1, 220}, {1, 420}, {1, 700} };

// the healing jingle: written for TamaPoke, not the games' Center melody
static const Note N_HEAL[] = { {523, 110}, {659, 110}, {784, 110}, {659, 110}, {698, 110}, {880, 110},
                               {1047, 260}, {0, 80}, {784, 140}, {1047, 420} };

// a need is very low: two soft tones, easy to tell from everything else
static const Note N_NEED[] = { {880, 90}, {0, 70}, {880, 90} };
// a pickaxe on rock: a hard noise strike, then a short metallic ring that dies at once
static const Note N_PICK[] = { {200, 24}, {2300, 22}, {1500, 70} };

static const SfxDef SFX[SFX_COUNT] = {
  {N_TAP, 1}, {N_EAT, 3}, {N_PLAY, 2}, {N_HEART, 2}, {N_HATCH, 4},
  {N_EVOLVE, 5}, {N_MEDAL, 5}, {N_DENY, 2}, {N_BYE, 3}, {N_LEVEL, 2},
  {N_HIT, 2}, {N_BEAM, 3}, {N_STATUS, 3}, {N_SUPER, 3}, {N_FAINT, 4},
  {N_VICTORY, 6}, {N_THUNDER, 3}, {N_HEAL, 10}, {N_NEED, 3}, {N_PICK, 3},
};

// A loop, not a one-shot: the task walks it and starts over.
static const Note M_BATTLE[] = {
  {392, 150}, {523, 150}, {659, 150}, {523, 150},
  {440, 150}, {587, 150}, {698, 150}, {587, 150},
  {392, 150}, {523, 150}, {659, 200}, {0, 100},
  {659, 120}, {587, 120}, {523, 120}, {440, 240}, {0, 160},
};
static const Note M_VICTORY[] = {
  {784, 140}, {880, 140}, {988, 140}, {1047, 420}, {0, 200},
};
struct TuneDef { const Note *n; uint8_t len; bool loop; };
static const TuneDef MUSIC[] = {
  { nullptr, 0, false },
  { M_BATTLE, 17, true },
  { M_VICTORY, 5, false },
};
static volatile uint8_t gMusic = MUS_NONE;
static volatile uint8_t gVol = 50;   // 0..100

static int16_t buf[256 * 2];  // interleaved stereo (L=R)
static int16_t mono[256];

// Sends n stereo frames of buf to the DAC.
static void i2sOut(size_t n) {
#ifdef TP_BOARD_146
  // 32-bit slots give the 64 BCK per frame the PCM5101's PLL needs at 16 kHz.
  static int32_t wide[256 * 2];
  for (size_t i = 0; i < n * 2; i++) wide[i] = (int32_t)buf[i] * 65536;
  i2s.write((uint8_t *)wide, n * 8);
#else
  i2s.write((uint8_t *)buf, n * 4);
#endif
}
static GbSynth gSyn;

// The sleep menu's lullaby: Brahms' "Wiegenlied" (1868, public domain), soft
// and once through. Written in Hz and turned into Game Boy notes on first use.
struct LullabyNote { uint16_t hz, ms; };
static const LullabyNote LULLABY_HZ[] = {
  { 330, 250 }, { 330, 250 }, { 392, 1000 }, { 330, 250 }, { 330, 250 }, { 392, 1000 },
  { 330, 250 }, { 392, 250 }, { 523, 500 }, { 494, 750 }, { 440, 250 }, { 440, 500 }, { 392, 500 },
  { 294, 250 }, { 330, 250 }, { 349, 500 }, { 294, 500 }, { 294, 250 }, { 330, 250 }, { 349, 1000 },
  { 294, 250 }, { 349, 250 }, { 494, 250 }, { 440, 250 }, { 392, 500 }, { 494, 500 }, { 523, 1500 },
};
#define LULLABY_N (sizeof(LULLABY_HZ) / sizeof(LULLABY_HZ[0]))
// The places' tunes, all traditional or long out of copyright.
#define Q 380   // a crotchet
static const LullabyNote TWINKLE_HZ[] = {     // "Twinkle, Twinkle, Little Star"
  {262,Q},{262,Q},{392,Q},{392,Q},{440,Q},{440,Q},{392,2*Q},{349,Q},{349,Q},{330,Q},{330,Q},{294,Q},{294,Q},{262,2*Q},
  {392,Q},{392,Q},{349,Q},{349,Q},{330,Q},{330,Q},{294,2*Q},{392,Q},{392,Q},{349,Q},{349,Q},{330,Q},{330,Q},{294,2*Q},
  {262,Q},{262,Q},{392,Q},{392,Q},{440,Q},{440,Q},{392,2*Q},{349,Q},{349,Q},{330,Q},{330,Q},{294,Q},{294,Q},{262,2*Q},{0,2*Q},
};
static const LullabyNote FRERE_HZ[] = {       // "Frere Jacques"
  {262,Q},{294,Q},{330,Q},{262,Q},{262,Q},{294,Q},{330,Q},{262,Q},{330,Q},{349,Q},{392,2*Q},{330,Q},{349,Q},{392,2*Q},
  {392,Q/2},{440,Q/2},{392,Q/2},{349,Q/2},{330,Q},{262,Q},{392,Q/2},{440,Q/2},{392,Q/2},{349,Q/2},{330,Q},{262,Q},
  {262,Q},{196,Q},{262,2*Q},{262,Q},{196,Q},{262,2*Q},{0,2*Q},
};
static const LullabyNote ODE_HZ[] = {         // Beethoven, "Ode to Joy"
  {330,Q},{330,Q},{349,Q},{392,Q},{392,Q},{349,Q},{330,Q},{294,Q},{262,Q},{262,Q},{294,Q},{330,Q},{330,3*Q/2},{294,Q/2},{294,2*Q},
  {330,Q},{330,Q},{349,Q},{392,Q},{392,Q},{349,Q},{330,Q},{294,Q},{262,Q},{262,Q},{294,Q},{330,Q},{294,3*Q/2},{262,Q/2},{262,2*Q},{0,2*Q},
};
static const LullabyNote CUCARACHA_HZ[] = {   // "La Cucaracha"
  {392,Q/2},{392,Q/2},{392,Q/2},{523,Q},{659,3*Q/2},{392,Q/2},{392,Q/2},{392,Q/2},{523,Q},{659,3*Q/2},
  {523,Q/2},{523,Q/2},{494,Q/2},{494,Q/2},{440,Q/2},{440,Q/2},{392,2*Q},{0,Q},
  {392,Q/2},{392,Q/2},{392,Q/2},{494,Q},{587,3*Q/2},{392,Q/2},{392,Q/2},{392,Q/2},{494,Q},{587,3*Q/2},
  {784,Q/2},{698,Q/2},{659,Q/2},{587,Q/2},{523,Q/2},{494,Q/2},{523,2*Q},{0,2*Q},
};
#undef Q
struct HzTune { const LullabyNote *n; uint16_t len; };
static const HzTune PLACE_TUNES[4] = {
  { TWINKLE_HZ, sizeof(TWINKLE_HZ) / sizeof(LullabyNote) },
  { FRERE_HZ, sizeof(FRERE_HZ) / sizeof(LullabyNote) },
  { ODE_HZ, sizeof(ODE_HZ) / sizeof(LullabyNote) },
  { CUCARACHA_HZ, sizeof(CUCARACHA_HZ) / sizeof(LullabyNote) },
};
#define PLACE_TUNE_MAX 64
static MusicNote gPlaceTune[PLACE_TUNE_MAX];
static uint16_t gPlaceTuneN = 0;
static uint8_t gPlaceTuneFor = MUS_NONE;
static uint16_t hzToGb(uint16_t hz);
static MusicNote gLullaby1[LULLABY_N];
static const MusicNote gLullaby2[1] = { { 0, 2, 0, 0, 0, 60000 } };   // the second voice rests
static void buildLullaby() {
  if (gLullaby1[0].ms) return;
  for (uint16_t i = 0; i < LULLABY_N; i++)
    gLullaby1[i] = { hzToGb(LULLABY_HZ[i].hz), 2, 8, 0, 0, LULLABY_HZ[i].ms };
}

// The SFX tables are written in Hz; the synth speaks the Game Boy's frequency
// register. Converting here means the cues did not have to be rewritten.
static uint16_t hzToGb(uint16_t hz) {
  if (!hz) return 0;
  int32_t f = 2048 - (int32_t)(131072u / hz);
  return (f < 0 || f > 2047) ? 0 : (uint16_t)f;
}

// plays a tone (or silence if f==0) with an anti-click attack/decay ramp
static void playTone(uint16_t f, uint16_t ms) {
  if (!gVol) { delay(ms); return; }   // muted: keep the timing, make no sound
  int total = SAMPLE_RATE * ms / 1000;
  int half = f ? (SAMPLE_RATE / (2 * f)) : 0;  // medio periodo en muestras
  const int16_t amp = (int16_t)(50 * (gVol > 100 ? 100 : gVol));  // 0..5000
  int phase = 0, done = 0;
  bool high = true;
  while (done < total) {
    int n = total - done; if (n > 256) n = 256;
    for (int i = 0; i < n; i++) {
      int16_t s = 0;
      if (f) {
        s = high ? amp : -amp;
        int idx = done + i;
        if (idx < 64) s = (int16_t)(s * idx / 64);                 // attack
        else if (idx > total - 96) s = (int16_t)(s * (total - idx) / 96);  // decay
        if (++phase >= half) { phase = 0; high = !high; }
      }
      buf[i * 2] = s; buf[i * 2 + 1] = s;
    }
    i2sOut(n);
    done += n;
  }
}

// Renders `ms` of audio and pushes it to the codec. Everything sounds through
// here now -- there is no separate "play a tone" path any more, which is what
// lets music keep going while an effect cuts across it.
static void pump(uint32_t ms) {
  uint32_t left = (uint32_t)((uint64_t)ms * GB_RATE / 1000);
  while (left) {
    size_t n = left > 256 ? 256 : left;
    gSyn.render(mono, n, gVol);
    for (size_t i = 0; i < n; i++) { buf[i * 2] = mono[i]; buf[i * 2 + 1] = mono[i]; }
    i2sOut(n);
    left -= n;
  }
}

static void audioTask(void *) {
  uint8_t id;
  // where each music channel has got to, and when its current note ends
  uint16_t mi1 = 0, mi2 = 0;
  uint32_t at1 = 0, at2 = 0, clock = 0;
  uint8_t playing = MUS_NONE;
  bool ampOn = false;
  uint32_t tailMs = 0;

  for (;;) {
    uint8_t m = gMusic;
    bool wantAudio = (m != MUS_NONE) || gSyn.busy();
    if (!gOn || !gReady) { gSyn.allOff(); m = MUS_NONE; wantAudio = false; }

    // A cry is played like an effect: it takes all three voices until it ends.
    int16_t cryDex;
    if (xQueueReceive(gCryQ, &cryDex, 0) == pdTRUE) {
      CryPlayer cp;
      if (gOn && gReady && cp.begin(cryDex)) {
        if (!ampOn) { ampSet(true); delay(6); ampOn = true; }
        gSyn.allOff();
        uint32_t ms;
        while ((ms = cp.step(gSyn)) != 0) pump(ms);
        pump(60);                        // let the last note's tail ring out
        // the music clock does not know time passed, so restart the tune cleanly
        playing = MUS_NONE;
      }
      continue;
    }

    // An effect always wins the melody voice. With three voices a cue that
    // mixed politely underneath would just be mud; cutting through is both
    // simpler and the right priority.
    if (xQueueReceive(gQ, &id, wantAudio ? 0 : pdMS_TO_TICKS(40)) == pdTRUE) {
      if (gOn && gReady && id < SFX_COUNT) {
        if (!ampOn) { ampSet(true); delay(6); ampOn = true; }
        const SfxDef &d = SFX[id];
        for (uint8_t i = 0; i < d.len; i++) {
          uint16_t f = hzToGb(d.n[i].f);
          // percussion for the impact cues, a pulse for everything else
          if (id == SFX_THUNDER)
            gSyn.noise((uint8_t)(12 - i * 3), -1, 6, d.n[i].ms, (uint16_t)(70 + i * 45));
          else if (id == SFX_HIT || id == SFX_FAINT)
            gSyn.noise(13, -1, 2, d.n[i].ms, (uint16_t)(4 + i * 4));
          else if (id == SFX_PICK)
            { if (i == 0) gSyn.noise(14, -1, 1, d.n[i].ms, 3); else gSyn.note(0, f, 2, 15, -1, 1, d.n[i].ms); }
          else if (f)
            gSyn.note(0, f, 1, 14, -1, 4, d.n[i].ms);
          else
            gSyn.silence(0);
          pump(d.n[i].ms);
        }
      }
      continue;
    }

    if (m == MUS_NONE) {
      // Every pass here renders or leads to a wait: with the synth quiet, the
      // queue read above blocks for 40 ms on the next pass.
      uint32_t tail = gbQuietStep(gSyn, playing != MUS_NONE, tailMs);
      playing = MUS_NONE; mi1 = mi2 = 0; at1 = at2 = clock = 0;
      if (tail) { pump(tail); continue; }
      if (ampOn) { ampSet(false); ampOn = false; }
      continue;
    }

    tailMs = 0;
    if (m != playing) { playing = m; mi1 = mi2 = 0; at1 = at2 = clock = 0; }
    if (!ampOn) { ampSet(true); delay(6); ampOn = true; }

    // 0 = the gym leader battle, 3 = the victory fanfare. Winning used to play
    // index 2, which is the WILD BATTLE theme -- so a win sounded like the fight
    // had started again.
    buildLullaby();
    static const MusicTrack LULLABY = { gLullaby1, (uint16_t)LULLABY_N, gLullaby2, 1, "lullaby" };
    if (m >= MUS_TWINKLE && m != gPlaceTuneFor) {        // a place's tune: into notes, softly
      const HzTune &h = PLACE_TUNES[m - MUS_TWINKLE];
      gPlaceTuneN = h.len > PLACE_TUNE_MAX ? PLACE_TUNE_MAX : h.len;
      for (uint16_t i = 0; i < gPlaceTuneN; i++) gPlaceTune[i] = { hzToGb(h.n[i].hz), 2, 6, 0, 0, h.n[i].ms };
      gPlaceTuneFor = m;
    }
    static MusicTrack PLACE = { gPlaceTune, 0, gLullaby2, 1, "place" };
    PLACE.n1 = gPlaceTuneN;
    const MusicTrack &t = (m >= MUS_TWINKLE) ? PLACE : (m == MUS_LULLABY) ? LULLABY : MUSIC_TBL[(m == MUS_VICTORY) ? 3 : 0];
    // start whichever channel is due
    if (clock >= at1) {
      if (mi1 >= t.n1) {                       // loop, or stop a one-shot
        if (m == MUS_VICTORY || m == MUS_LULLABY) { gMusic = MUS_NONE; continue; }
        mi1 = 0; at1 = clock;
      }
      const MusicNote &n = t.ch1[mi1++];
      if (n.freq) gSyn.note(0, n.freq, n.duty, n.vol, n.envDir, n.envPeriod, n.ms);
      else gSyn.silence(0);
      at1 = clock + n.ms;
    }
    if (clock >= at2) {
      if (mi2 >= t.n2) { mi2 = 0; at2 = clock; }
      const MusicNote &n = t.ch2[mi2++];
      if (n.freq) gSyn.note(1, n.freq, n.duty, n.vol, n.envDir, n.envPeriod, n.ms);
      else gSyn.silence(1);
      at2 = clock + n.ms;
    }
    uint32_t next = (at1 < at2) ? at1 : at2;
    if (next <= clock) next = clock + 5;
    uint32_t step = next - clock;
    if (step > 60) step = 60;                  // stay responsive to an effect
    pump(step);
    clock += step;
  }
}

void audioMusic(uint8_t id) { gMusic = (id <= MUS_LAST) ? id : MUS_NONE; }
uint8_t audioMusicNow() { return gMusic; }

void audioSetVolume(uint8_t v) { gVol = v > 100 ? 100 : v; }
void audioSaveVolume() {
  Preferences p;
  p.begin("tamapoke", false);
  p.putUChar("vol2", gVol);
  p.end();
}
uint8_t audioVolume() { return gVol; }

void audioBegin() {
  // I2S first: starts the MCLK the codec needs to lock on
#ifndef TP_BOARD_146
  pinMode(PA, OUTPUT);
#endif
  ampSet(false);   // amp off; the task turns it on when playing

  i2s.setPins(I2S_BCK_IO, I2S_WS_IO, I2S_DO_IO, I2S_DI_IO, I2S_MCK_IO);
#ifdef TP_BOARD_146
  const i2s_data_bit_width_t bits = I2S_DATA_BIT_WIDTH_32BIT;
#else
  const i2s_data_bit_width_t bits = I2S_DATA_BIT_WIDTH_16BIT;
#endif
  if (!i2s.begin(I2S_MODE_STD, SAMPLE_RATE, bits,
                 I2S_SLOT_MODE_STEREO, I2S_STD_SLOT_BOTH)) {
    Serial.println("I2S begin failed");
    return;
  }
#ifndef TP_BOARD_146   // the PCM5101 has no control bus
  if (!es8311Init()) { Serial.println("ES8311 not responding (audio off)"); return; }
#endif

  Preferences p;
  p.begin("tamapoke", true);
  gOn = p.getBool("snd", true);
  // "vol2" is 0..100. Saves from before that only have "vol" (0..10), which
  // scales up rather than being reread as 0..100 percent.
  if (p.isKey("vol2")) gVol = p.getUChar("vol2", 50);
  else gVol = p.getUChar("vol", 7) * 10;
  if (gVol > 100) gVol = 50;
  p.end();

  gReady = true;
  gQ = xQueueCreate(8, sizeof(uint8_t));
  gCryQ = xQueueCreate(2, sizeof(int16_t));
  xTaskCreatePinnedToCore(audioTask, "audio", 4096, nullptr, 1, nullptr, 0);
  sfxPlay(SFX_HATCH);  // boot jingle (confirms it sounds)
}

static volatile bool gQuiet = false;
void audioSetQuiet(bool on) { gQuiet = on; }

void sfxPlay(uint8_t id) {
  if (gReady && gOn && !gQuiet && gQ) xQueueSend(gQ, &id, 0);  // dropped if the queue is full
}

void audioCry(int16_t dex) {
  if (gReady && gOn && !gQuiet && gCryQ && cryHas(dex)) xQueueSend(gCryQ, &dex, 0);
}

void audioSetEnabled(bool on) {
  gOn = on;
  Preferences p;
  p.begin("tamapoke", false);
  p.putBool("snd", on);
  p.end();
}
bool audioEnabled() { return gOn; }
