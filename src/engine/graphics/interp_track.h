/**
 * @file    engine/graphics/interp_track.h
 * @brief   The tracks, cut detection and matrix blend every interpolated
 *          engine object shares.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <algorithm>
#include <cmath>

#include <rex/types.h>

#include "core/mem.h"
#include "engine/graphics/field_camera.h"
#include "engine/graphics/frame_clock.h"
#include "engine/graphics/frame_interp.h"
#include "gpu/gpu.h"

namespace bd::engine {

inline constexpr double kEventCutSpacing = kTickSeconds * 1.5;
inline constexpr double kCutRunSpacing = kTickSeconds * 2.5;
inline constexpr u64 kStaleFrames = 4;
inline constexpr float kViewCutRotDot = 0.90f;
inline constexpr float kEventViewCutStep = 2.0f;
inline constexpr u32 kMaxCutRun = 1;
inline constexpr float kCutDistance = 128.0f;
inline constexpr float kCutRatio = 10.0f;
inline constexpr float kCutFloor = 20.0f;
inline constexpr float kStepBlend = 0.25f;
inline constexpr float kObjCutRotDot = 0.25f;
inline constexpr u16 kTrustedStreak = 8;
inline constexpr float kBasisLerpSafe = 0.02f;
inline constexpr int kRow[3] = {0, 4, 8};
inline constexpr u64 kEffHistoryLinger = 4;

inline void ReadFloats(const be_f32 *p, float *out, int n) {
  for (int i = 0; i < n; ++i)
    out[i] = p[i];
}

inline void WriteFloats(be_f32 *p, const float *in, int n) {
  for (int i = 0; i < n; ++i)
    p[i] = in[i];
}

inline float EntityAlpha(double lastChange) {
  const double held = FrameTime() - lastChange;
  return float(std::clamp(held / kTickSeconds, 0.0, 1.0));
}

inline float DistSq(const float a[3], const float b[3]) {
  const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
  return dx * dx + dy * dy + dz * dz;
}

inline void LerpElements(const float *a, const float *b, float t, float *out,
                         int floats) {
  for (int i = 0; i < floats; ++i)
    out[i] = a[i] + (b[i] - a[i]) * t;
}

template <typename Map> void PruneStale(Map &m, u64 frame) {
  std::erase_if(m, [frame](const auto &kv) {
    return frame - kv.second.lastSeen > kStaleFrames;
  });
}

// A guest block the engine reads a served value from. Reset zeroes it and
// nothing frees it, because after the title unloaded the host heap sits in
// the memory the title released.
class Scratch {
public:
  u32 Reserve(u32 bytes) {
    if (address_ == 0)
      address_ = gpu::HostHeap::Get().AllocGuest((bytes + 15u) & ~15u, 16);
    return address_;
  }

  u32 Write(const float *v, int n) {
    if (!Reserve(u32(n) * 4))
      return 0;
    WriteFloats(mem::at<be_f32>(address_), v, n);
    return address_;
  }

  u32 Address() const { return address_; }
  void Reset() { address_ = 0; }

private:
  u32 address_ = 0;
};

// The tick of the last rewrite, to find a value written twice in one tick.
struct RewriteTick {
  u64 tick = ~0ull;

  void Mark() { tick = TickCount(); }

  bool Repeated() {
    const u64 now = TickCount();
    const bool same = tick == now;
    tick = now;
    return same;
  }
};

struct StepGauge {
  float avgStep = 0.0f;
  u32 cutRun = 0;

  static float Blend(float avgStep, float step) {
    return avgStep > 0.0f ? avgStep + (step - avgStep) * kStepBlend : step;
  }

  static bool Discontinuous(float step, float avgStep) {
    return step > kCutFloor && (avgStep <= 0.0f || step > avgStep * kCutRatio);
  }

  bool Roll(float step, double spacing, bool discontinuous, bool hard) {
    discontinuous = discontinuous || Discontinuous(step, avgStep);
    if (spacing > kCutRunSpacing)
      cutRun = 0;
    const bool cut = hard || (discontinuous && cutRun < kMaxCutRun);
    cutRun = discontinuous ? cutRun + 1 : 0;
    if (!cut)
      avgStep = Blend(avgStep, step);
    return cut;
  }
};

enum class Roll { Held, Shared, Rolled };

template <int N> struct Track {
  float prev[N] = {};
  float curr[N] = {};
  double lastChange = 0.0;
  double spacing = 0.0;
  u64 changeTick = ~0ull;
  RewriteTick rewrite;
  u64 lastSeen = 0;
  bool valid = false;

  Roll Advance(const float live[N], double now) {
    if (valid && std::equal(curr, curr + N, live))
      return Roll::Held;
    if (!valid) {
      std::copy_n(live, N, prev);
      std::copy_n(live, N, curr);
      valid = true;
      lastChange = now;
      rewrite.Mark();
      return Roll::Held;
    }
    spacing = now - lastChange;
    const bool fast = rewrite.Repeated();
    std::copy_n(fast ? live : curr, N, prev);
    std::copy_n(live, N, curr);
    lastChange = now;
    changeTick = TickDue() ? TickCount() : ~0ull;
    return fast ? Roll::Shared : Roll::Rolled;
  }

  float Alpha() const {
    if (changeTick == TickCount())
      return engine::Alpha();
    if (changeTick == ~0ull)
      return EntityAlpha(lastChange);
    return 1.0f;
  }
};

inline void QuatFromRotation(const float r[3][3], float quat[4]) {
  const float trace = r[0][0] + r[1][1] + r[2][2];
  if (trace > 0.0f) {
    const float s = std::sqrt(trace + 1.0f) * 2.0f;
    quat[0] = 0.25f * s;
    quat[1] = (r[1][2] - r[2][1]) / s;
    quat[2] = (r[2][0] - r[0][2]) / s;
    quat[3] = (r[0][1] - r[1][0]) / s;
  } else if (r[0][0] > r[1][1] && r[0][0] > r[2][2]) {
    const float s = std::sqrt(1.0f + r[0][0] - r[1][1] - r[2][2]) * 2.0f;
    quat[0] = (r[1][2] - r[2][1]) / s;
    quat[1] = 0.25f * s;
    quat[2] = (r[0][1] + r[1][0]) / s;
    quat[3] = (r[0][2] + r[2][0]) / s;
  } else if (r[1][1] > r[2][2]) {
    const float s = std::sqrt(1.0f + r[1][1] - r[0][0] - r[2][2]) * 2.0f;
    quat[0] = (r[2][0] - r[0][2]) / s;
    quat[1] = (r[0][1] + r[1][0]) / s;
    quat[2] = 0.25f * s;
    quat[3] = (r[1][2] + r[2][1]) / s;
  } else {
    const float s = std::sqrt(1.0f + r[2][2] - r[0][0] - r[1][1]) * 2.0f;
    quat[0] = (r[0][1] - r[1][0]) / s;
    quat[1] = (r[0][2] + r[2][0]) / s;
    quat[2] = (r[1][2] + r[2][1]) / s;
    quat[3] = 0.25f * s;
  }
}

inline void RotationFromQuat(const float quat[4], float r[3][3]) {
  const float w = quat[0], x = quat[1], y = quat[2], z = quat[3];
  r[0][0] = 1.0f - 2.0f * (y * y + z * z);
  r[0][1] = 2.0f * (x * y + z * w);
  r[0][2] = 2.0f * (x * z - y * w);
  r[1][0] = 2.0f * (x * y - z * w);
  r[1][1] = 1.0f - 2.0f * (x * x + z * z);
  r[1][2] = 2.0f * (y * z + x * w);
  r[2][0] = 2.0f * (x * z + y * w);
  r[2][1] = 2.0f * (y * z - x * w);
  r[2][2] = 1.0f - 2.0f * (x * x + y * y);
}

inline void Cross(const float a[3], const float b[3], float out[3]) {
  out[0] = a[1] * b[2] - a[2] * b[1];
  out[1] = a[2] * b[0] - a[0] * b[2];
  out[2] = a[0] * b[1] - a[1] * b[0];
}

// The closest rotation to a basis, by Newton polar iteration: averaging a
// matrix with its own inverse transpose converges on the orthogonal factor.
inline bool PolarRotation(const float basis[3][3], float r[3][3]) {
  float c0[3];
  Cross(basis[1], basis[2], c0);
  const float det0 =
      basis[0][0] * c0[0] + basis[0][1] * c0[1] + basis[0][2] * c0[2];
  if (!(std::fabs(det0) > 1e-12f))
    return false;
  // Each pass halves the distance to unit singular values, so a basis far from
  // unit scale would spend most of its passes getting near one. Scaling a
  // basis does not move its polar factor, so normalize the determinant first
  // and every bone converges in the same few passes whatever its scale.
  const float norm = 1.0f / std::cbrt(std::fabs(det0));
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j)
      r[i][j] = basis[i][j] * norm;
  for (int iter = 0; iter < 8; ++iter) {
    float c[3][3];
    Cross(r[1], r[2], c[0]);
    Cross(r[2], r[0], c[1]);
    Cross(r[0], r[1], c[2]);
    const float det = r[0][0] * c[0][0] + r[0][1] * c[0][1] + r[0][2] * c[0][2];
    if (!(std::fabs(det) > 1e-12f))
      return false;
    float worst = 0.0f;
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j) {
        const float next = 0.5f * (r[i][j] + c[i][j] / det);
        worst = std::max(worst, std::fabs(next - r[i][j]));
        r[i][j] = next;
      }
    if (worst < 1e-6f)
      break;
  }
  return true;
}

// A bone basis is a rotation times a stretch, not a rotation times three
// per-axis scales. BD skeletons carry shear, and normalizing the rows to pull a
// rotation out removes it, so recomposing hands back a different basis than it
// was given. Keeping the whole remainder makes both endpoints exact.
inline bool DecomposeAffine(const float *m, float quat[4],
                            float stretch[3][3]) {
  float basis[3][3];
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j)
      basis[i][j] = m[kRow[i] + j];
  float r[3][3];
  if (!PolarRotation(basis, r))
    return false;
  float c[3];
  Cross(r[1], r[2], c);
  if (r[0][0] * c[0] + r[0][1] * c[1] + r[0][2] * c[2] < 0.0f)
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j)
        r[i][j] = -r[i][j];
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) {
      float sum = 0.0f;
      for (int k = 0; k < 3; ++k)
        sum += basis[i][k] * r[j][k];
      stretch[i][j] = sum;
    }
  QuatFromRotation(r, quat);
  return true;
}

inline void ComposeAffine(const float quat[4], const float stretch[3][3],
                          float *m) {
  float r[3][3];
  RotationFromQuat(quat, r);
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) {
      float sum = 0.0f;
      for (int k = 0; k < 3; ++k)
        sum += stretch[i][k] * r[k][j];
      m[kRow[i] + j] = sum;
    }
}

// The parts of a matrix blend that depend only on its endpoints, so a pair
// blended on many frames decomposes once.
struct MatrixBlend {
  bool affine = false;
  float qa[4] = {};
  float qb[4] = {};
  float stretchA[3][3] = {};
  float stretchB[3][3] = {};

  static MatrixBlend Prepare(const float a[16], const float b[16]) {
    MatrixBlend p;
    bool turning = false;
    for (int i = 0; i < 3 && !turning; ++i)
      for (int j = 0; j < 3; ++j)
        if (std::fabs(a[kRow[i] + j] - b[kRow[i] + j]) > kBasisLerpSafe) {
          turning = true;
          break;
        }
    if (!turning || !DecomposeAffine(a, p.qa, p.stretchA) ||
        !DecomposeAffine(b, p.qb, p.stretchB))
      return p;
    const float dot = p.qa[0] * p.qb[0] + p.qa[1] * p.qb[1] +
                      p.qa[2] * p.qb[2] + p.qa[3] * p.qb[3];
    if (dot < 0.0f)
      for (float &v : p.qb)
        v = -v;
    p.affine = true;
    return p;
  }

  void Apply(const float a[16], const float b[16], float t,
             float out[16]) const {
    if (!affine) {
      LerpElements(a, b, t, out, 16);
      return;
    }
    float q[4];
    float len = 0.0f;
    for (int i = 0; i < 4; ++i) {
      q[i] = qa[i] + (qb[i] - qa[i]) * t;
      len += q[i] * q[i];
    }
    len = std::sqrt(len);
    if (!(len > 1e-6f)) {
      LerpElements(a, b, t, out, 16);
      return;
    }
    for (int i = 0; i < 4; ++i)
      q[i] /= len;
    float stretch[3][3];
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j)
        stretch[i][j] = stretchA[i][j] + (stretchB[i][j] - stretchA[i][j]) * t;
    ComposeAffine(q, stretch, out);
    static constexpr int kPassthrough[] = {3, 7, 11, 12, 13, 14, 15};
    for (const int i : kPassthrough)
      out[i] = a[i] + (b[i] - a[i]) * t;
  }

  static void Lerp(const float a[16], const float b[16], float t,
                   float out[16]) {
    Prepare(a, b).Apply(a, b, t, out);
  }
};

inline void EyeFromView(const float v[16], float eye[3]) {
  const float tx = v[12], ty = v[13], tz = v[14];
  eye[0] = -(tx * v[0] + ty * v[1] + tz * v[2]);
  eye[1] = -(tx * v[4] + ty * v[5] + tz * v[6]);
  eye[2] = -(tx * v[8] + ty * v[9] + tz * v[10]);
}

inline void LerpView(const float a[16], const float b[16], float t,
                     float out[16]) {
  float ea[3], eb[3];
  EyeFromView(a, ea);
  EyeFromView(b, eb);
  MatrixBlend::Lerp(a, b, t, out);
  float eye[3];
  for (int i = 0; i < 3; ++i)
    eye[i] = ea[i] + (eb[i] - ea[i]) * t;
  for (int j = 0; j < 3; ++j)
    out[12 + j] =
        -(eye[0] * out[j] + eye[1] * out[4 + j] + eye[2] * out[8 + j]);
}

inline void TurnView(float v[16], const PendingLook &look) {
  float eye[3];
  EyeFromView(v, eye);
  const float *p = look.pivot;
  const float cy = std::cos(look.yaw);
  const float sy = std::sin(look.yaw);
  const auto yaw = [&](const float x[3], float out[3]) {
    out[0] = x[0] * cy + x[2] * sy;
    out[1] = x[1];
    out[2] = x[2] * cy - x[0] * sy;
  };
  float off[3] = {eye[0] - p[0], eye[1] - p[1], eye[2] - p[2]};
  float turned[3];
  yaw(off, turned);
  const float flat = std::sqrt(turned[0] * turned[0] + turned[2] * turned[2]);
  float axis[3] = {0.0f, 0.0f, 0.0f};
  const bool pitched = look.pitch != 0.0f && flat > 1e-3f;
  if (pitched) {
    axis[0] = -turned[2] / flat;
    axis[2] = turned[0] / flat;
  }
  const float cp = std::cos(look.pitch);
  const float sp = std::sin(look.pitch);
  const auto turn = [&](const float x[3], float out[3]) {
    float y[3];
    yaw(x, y);
    if (!pitched) {
      std::copy_n(y, 3, out);
      return;
    }
    const float cross[3] = {axis[1] * y[2] - axis[2] * y[1],
                            axis[2] * y[0] - axis[0] * y[2],
                            axis[0] * y[1] - axis[1] * y[0]};
    const float along = axis[0] * y[0] + axis[1] * y[1] + axis[2] * y[2];
    for (int i = 0; i < 3; ++i)
      out[i] = y[i] * cp + cross[i] * sp + axis[i] * along * (1.0f - cp);
  };

  float rm[3][3];
  for (int i = 0; i < 3; ++i) {
    const float basis[3] = {i == 0 ? 1.0f : 0.0f, i == 1 ? 1.0f : 0.0f,
                            i == 2 ? 1.0f : 0.0f};
    turn(basis, rm[i]);
  }
  float r[3][3];
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j)
      r[i][j] = v[4 * i + j];
  float q[3];
  for (int i = 0; i < 3; ++i)
    q[i] = p[i] - (p[0] * rm[i][0] + p[1] * rm[i][1] + p[2] * rm[i][2]);
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j)
      v[4 * i + j] =
          rm[0][i] * r[0][j] + rm[1][i] * r[1][j] + rm[2][i] * r[2][j];
  for (int j = 0; j < 3; ++j)
    v[12 + j] += q[0] * r[0][j] + q[1] * r[1][j] + q[2] * r[2][j];
}

inline float MinRowDot(const float *cur, const float *prv) {
  float worst = 1.0f;
  for (int r = 0; r < 12; r += 4) {
    float dot = 0.0f, mc = 0.0f, mp = 0.0f;
    for (int i = r; i < r + 3; ++i) {
      const float c = cur[i], p = prv[i];
      dot += c * p;
      mc += c * c;
      mp += p * p;
    }
    const float denom = std::sqrt(mc * mp);
    if (denom > 1e-6f && dot / denom < worst)
      worst = dot / denom;
  }
  return worst;
}

struct MatrixTrack : Track<16> {
  StepGauge gauge;
  bool cut = false;
  bool derived = false;

  void DetectCut();

  // Both return true when the value was rewritten within the tick, and out
  // then holds the live matrix.
  bool ServeView(const float live[16], double now, float out[16]) {
    const Roll roll = Advance(live, now);
    if (roll == Roll::Shared) {
      std::copy_n(live, 16, out);
      return true;
    }
    if (roll == Roll::Rolled)
      DetectCut();
    if (FrameInterp::Get().CutThisTick() || (derived && cut))
      std::copy_n(curr, 16, out);
    else
      LerpView(prev, curr, Alpha(), out);
    return false;
  }

  bool ServeProj(const float live[16], double now, float out[16]) {
    if (Advance(live, now) == Roll::Shared) {
      std::copy_n(live, 16, out);
      return true;
    }
    if (FrameInterp::Get().CutThisTick())
      std::copy_n(curr, 16, out);
    else
      LerpElements(prev, curr, Alpha(), out, 16);
    return false;
  }
};

} // namespace bd::engine
