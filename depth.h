#pragma once
// The creature wanders over the whole ground, in depth as well as sideways: up to PET_DEPTH_FAR rows towards the
// horizon (higher on the screen, drawn smaller) and PET_DEPTH_NEAR rows towards the viewer (lower, full size). Pure
// functions so a test can walk it without a screen.
#define PET_DEPTH_FAR 60
#define PET_DEPTH_NEAR 30
#define PET_DEPTH PET_DEPTH_NEAR   // the old name: how much nearer it can stand

// size in percent for a creature `y` rows off the ground line (+ nearer): 72 % at the far end, 100 % at the near end
static inline int depthZoom(int zoom, int y) {
  if (y < -PET_DEPTH_FAR) y = -PET_DEPTH_FAR;
  if (y > PET_DEPTH_NEAR) y = PET_DEPTH_NEAR;
  return zoom * (72 + (28 * (y + PET_DEPTH_FAR)) / (PET_DEPTH_FAR + PET_DEPTH_NEAR)) / 100;
}
// one frame of walking towards a depth: at most 2 rows, never past the target
static inline float depthStep(float y, float ty) {
  const float d = ty - y;
  if (d > -1.0f && d < 1.0f) return y;
  return y + (d > 0 ? (d < 2.0f ? d : 2.0f) : (d > -2.0f ? d : -2.0f));
}
// a depth to walk to from a random number
static inline float depthPick(long r) { return (float)(r % (PET_DEPTH_FAR + PET_DEPTH_NEAR + 1) - PET_DEPTH_FAR); }
// where along the ground line it walks to, from a random number: the whole width the side icons leave
#define PET_X_MIN 150
#define PET_X_MAX 316
static inline float walkPickX(long r) { return (float)(PET_X_MIN + r % (PET_X_MAX - PET_X_MIN + 1)); }
// the touch zone on the creature follows it: this far either side of its x, and down to the nearest it can stand
#define PET_ZONE_HALF 100
#define PET_ZONE_BOTTOM (310 + PET_DEPTH_NEAR)
