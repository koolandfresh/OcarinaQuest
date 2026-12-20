#pragma once

// The wrist screen's pointer: where the right controller's pointing ray (OpenXR's aim pose, -z
// ahead) meets the screen's quad (+z out of its face, towards the eyes). Header-only: its own
// tests build it alone.

#include <algorithm>
#include <cmath>

namespace Oot3dA32Window {

// v turned by the unit quaternion q (x, y, z, w)
inline void WristPointerRotate(const float q[4], const float v[3], float out[3]) {
  const float tx = 2.0F * (q[1] * v[2] - q[2] * v[1]);
  const float ty = 2.0F * (q[2] * v[0] - q[0] * v[2]);
  const float tz = 2.0F * (q[0] * v[1] - q[1] * v[0]);
  out[0] = v[0] + q[3] * tx + (q[1] * tz - q[2] * ty);
  out[1] = v[1] + q[3] * ty + (q[2] * tx - q[0] * tz);
  out[2] = v[2] + q[3] * tz + (q[0] * ty - q[1] * tx);
}

// The point of the screen (centre, facing, size in metres) the ray from `origin` along the aim
// orientation's -z meets: false if the ray starts behind the screen, points away from its face (or
// along it, past about 75 degrees from its normal), meets it further than maxMetres, or misses it
// by more than `margin`. local: metres from the screen's centre (x right, y up), held to its edges.
inline bool WristPointerHit(const float centre[3], const float facing[4], const float size[2], const float origin[3],
                            const float aim[4], float maxMetres, float margin, float local[2], float *metres) {
  const float inverse[4] = {-facing[0], -facing[1], -facing[2], facing[3]};
  const float offset[3] = {origin[0] - centre[0], origin[1] - centre[1], origin[2] - centre[2]};
  float start[3], direction[3], ahead[3];
  WristPointerRotate(inverse, offset, start);
  const float forward[3] = {0.0F, 0.0F, -1.0F};
  WristPointerRotate(aim, forward, ahead);
  WristPointerRotate(inverse, ahead, direction);
  if (!(start[2] > 0.0F) || !(direction[2] < -0.25F)) return false;
  const float along = -start[2] / direction[2];
  if (!(along <= maxMetres)) return false;
  const float x = start[0] + along * direction[0], y = start[1] + along * direction[1];
  const float halfWidth = 0.5F * size[0], halfHeight = 0.5F * size[1];
  if (std::abs(x) > halfWidth + margin || std::abs(y) > halfHeight + margin) return false;
  local[0] = std::clamp(x, -halfWidth, halfWidth);
  local[1] = std::clamp(y, -halfHeight, halfHeight);
  if (metres != nullptr) *metres = along;
  return true;
}

} // namespace Oot3dA32Window
