// The creature's wander in depth: it stays inside its band, shrinks with distance, and its walk really arrives.
#include <cstdio>
#include <cstdlib>
#include "../../../depth.h"
static int bad = 0;
static void ck(bool ok, const char *w) { printf("%s  %s\n", ok ? "PASS" : "FAIL", w); if (!ok) bad++; }
int main() {
  ck(depthZoom(120, -PET_DEPTH_FAR) < depthZoom(120, 0) && depthZoom(120, 0) < depthZoom(120, PET_DEPTH_NEAR), "further away is smaller, nearer is bigger");
  ck(depthZoom(120, PET_DEPTH_NEAR) == 120, "at the near end it is the old full size");
  ck(depthZoom(120, -PET_DEPTH_FAR) >= 120 * 71 / 100 && depthZoom(120, -PET_DEPTH_FAR) <= 120 * 73 / 100, "and about 72 % at the far end");
  ck(depthZoom(120, -999) == depthZoom(120, -PET_DEPTH_FAR) && depthZoom(120, 999) == 120, "a depth outside the band is clamped");
  float lo = 0, hi = 0, y = 0;
  srand(3);
  int walks = 0, arrived = 0;
  for (int w = 0; w < 500; w++) {
    const float ty = depthPick(rand());
    ck(ty >= -PET_DEPTH_FAR && ty <= PET_DEPTH_NEAR, "a picked depth is inside the band");
    bool ok = true; int frames = 0;
    while (y != ty && frames < 200) {
      const float ny = depthStep(y, ty);
      if (ny - y > 2.001f || y - ny > 2.001f) ok = false;   // never more than 2 rows a frame
      if (ny == y) break;                                     // within a row: it stops there
      y = ny; frames++;
      if (y < lo) lo = y; if (y > hi) hi = y;
    }
    walks++; if (ok && (y - ty < 1.0f && ty - y < 1.0f)) arrived++;
  }
  printf("      walked depth %.0f .. %.0f\n", lo, hi);
  ck(arrived == walks, "every walk in depth arrives within a row, at no more than 2 rows a frame");
  ck(lo >= -PET_DEPTH_FAR && hi <= PET_DEPTH_NEAR, "and it never leaves its band");
  ck(hi - lo > 80, "and over many walks it really uses the depth (not stuck on one line)");
  float xlo = 999, xhi = 0;
  for (int i = 0; i < 2000; i++) { const float x = walkPickX(rand()); if (x < xlo) xlo = x; if (x > xhi) xhi = x; }
  ck(xlo >= PET_X_MIN && xhi <= PET_X_MAX, "a picked x is inside the walk range");
  ck(xhi - xlo > 150, "and the walk covers the whole width, not only the middle");
  ck(233 - PET_ZONE_HALF > 0 && PET_X_MIN - PET_ZONE_HALF >= 40 && PET_X_MAX + PET_ZONE_HALF <= 426, "the touch zone at either end stays clear of the side icons");
  return bad ? 1 : 0;
}
