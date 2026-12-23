// scenetrim.h: a picture's flat border is painted over; a picture without one is left alone
#include <cstdio>
#include <vector>
#include "../../../scenetrim.h"
static int bad = 0;
static void ck(bool ok, const char *w) { printf("%s  %s\n", ok ? "PASS" : "FAIL", w); if (!ok) bad++; }
static uint16_t C(int r, int g, int b) { return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)); }

int main() {
  const int W = 60, H = 120;
  // sky gradient with a grey border of 6 rows on top and 4 dark rows at the bottom
  std::vector<uint16_t> img(W * H);
  for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) img[y * W + x] = C(150 + y / 4, 190 + y / 8, 230 - y / 4);
  for (int y = 0; y < 6; y++) for (int x = 0; x < W; x++) img[y * W + x] = C(144, 144, 136);
  for (int y = H - 4; y < H; y++) for (int x = 0; x < W; x++) img[y * W + x] = C(0, 3, 0);
  const uint16_t row6 = img[6 * W], rowLast = img[(H - 5) * W];
  const int n = sceneTrimMargins(img.data(), W, H);
  ck(n == 10, "six top rows and four bottom rows were repainted");
  bool top = true, bot = true;
  for (int y = 0; y < 6; y++) for (int x = 0; x < W; x++) if (img[y * W + x] != row6) top = false;
  for (int y = H - 4; y < H; y++) for (int x = 0; x < W; x++) if (img[y * W + x] != rowLast) bot = false;
  ck(top, "the top border now repeats the first real row");
  ck(bot, "the bottom border now repeats the last real row");
  ck(img[10 * W] == C(150 + 10 / 4, 190 + 10 / 8, 230 - 10 / 4), "the picture itself is untouched");

  // a picture with no border (a smooth gradient) must not change at all
  std::vector<uint16_t> clean(W * H);
  for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) clean[y * W + x] = C(150 + y / 4, 190 + y / 8, 230 - y / 4);
  std::vector<uint16_t> keep = clean;
  ck(sceneTrimMargins(clean.data(), W, H) == 0 && clean == keep, "a picture with no border is left alone");

  // a real horizon within the first rows is a step too: it would be taken for a border, so the threshold must be
  // high enough that ordinary scenery edges (a smaller step) pass. a 70 step must survive.
  std::vector<uint16_t> soft(W * H);
  for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) soft[y * W + x] = y < 5 ? C(130, 130, 130) : C(150, 160, 150);
  keep = soft;
  ck(sceneTrimMargins(soft.data(), W, H) == 0 && soft == keep, "a soft step (70) is not mistaken for a border");

  ck(sceneTrimMargins(nullptr, W, H) == 0 && sceneTrimMargins(clean.data(), W, 10) == 0, "null and tiny pictures are refused");
  printf(bad ? "FAILURES: %d\n" : "ALL PASSED\n", bad);
  return bad != 0;
}
