/**
 * @file    engine/menus/map_markers.cpp
 * @brief   Which sheet cell a gimmick draws from, how it pulses, and the quad
 *          batch it goes out through.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 * @license     BSD 3-Clause - see LICENSE
 */
#include "engine/menus/map_markers.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

#include "core/cvar_table.h"
#include "engine/frame_clock.h"
#include "engine/settings.h"

namespace bd::engine {

MapIcons::MapIcons()
    : target_{{"d2anime\\res\\", {"wrp_target"}}, 128, 128},
      target03_{{"d2anime\\res\\", {"wrp_target03"}}, 128, 128} {}

MapIcons &MapIcons::Get() {
  static MapIcons instance;
  return instance;
}

void MapIcons::Reset() {
  target_.list.Reset();
  target03_.list.Reset();
}

void MapIcons::Tick() {
  if (!bd::cvars::Get().map_gimmick_markers.Get())
    return;
  target_.list.Poll();
  target03_.list.Poll();
}

    namespace {

        // Cells of the two sheets, as d2anime\uv.csv names them.
constexpr UVRect kUvWrpPnt = {0.5f, 0.0f, 0.75f, 0.25f};
constexpr UVRect kUvWrpPntGlow = {0.75f, 0.0f, 1.0f, 0.25f};
constexpr UVRect kUvWrpHatenaLarge = {0.0f, 0.0f, 0.5f, 0.5f};
constexpr UVRect kUvWrpHatenaSmall = {0.0f, 0.5f, 0.5f, 1.0f};

        constexpr u32 kRgbMask = 0x00FFFFFFu;
        // A quad below this costs a draw and shows nothing.
        constexpr u32 kFaintAlpha = 10;

        // 42 ticks is 1.4 seconds at 30Hz. The two spreads turn a marker's world
        // position into its place in that period, so a field of them ripples rather
        // than blinking in lockstep.
        constexpr float kPulsePeriodSeconds = 1.4f;
        constexpr float kPulsePeriodTicks =
            static_cast<float>(kPulsePeriodSeconds / kTickSeconds);
        constexpr float kPulseSpreadX = 0.013f;
        constexpr float kPulseSpreadZ = 0.019f;

constexpr int kDiscSides = 16;

        float CurrentPulseBasePhase() {
            const u64 ticks = TickCount();
            if (ticks > 0) {
                return (static_cast<float>(ticks) + Alpha()) / kPulsePeriodTicks;
            }

            using Clock = std::chrono::steady_clock;
            static const auto kStartTime = Clock::now();
            const float elapsed = std::chrono::duration<float>(Clock::now() - kStartTime).count();
            return elapsed / kPulsePeriodSeconds;
        }

    } // namespace

    void QuadWriter::Draw(float cx, float cy, float halfW, float halfH, bool turned,
        u32 color) {
        const float c = turned ? kSqrtHalf : 1.0f;
        const float s = turned ? kSqrtHalf : 0.0f;
  const float xs[4] = {-halfW, -halfW, halfW, halfW};
  const float ys[4] = {-halfH, halfH, halfH, -halfH};
        const u32 shaded = ColorV::ScaleAlpha(color, alpha / 255.0f);

        PrimBegin(kTexturedQuad2D, z);
        PrimSetTexture(0, texture);
        for (int i = 0; i < 4; ++i)
            PrimPushVertex2D(cx + xs[i] * c - ys[i] * s, cy + xs[i] * s + ys[i] * c,
                kSolidU, kSolidV, shaded);
        PrimEnd();
        if (z - kMarkerZStep > zFloor)
            z -= kMarkerZStep;
    }

    void QuadWriter::DrawIcon(u32 tex, float cx, float cy, float halfW, float halfH,
                          const UVRect &uv, u32 color) {
        const u32 shaded = ColorV::ScaleAlpha(color, alpha / 255.0f);

        PrimBegin(kTexturedQuad2D, z);
        PrimSetTexture(0, tex);
        PrimPushVertex2D(cx - halfW, cy - halfH, uv.u0, uv.v0, shaded);
        PrimPushVertex2D(cx - halfW, cy + halfH, uv.u0, uv.v1, shaded);
        PrimPushVertex2D(cx + halfW, cy + halfH, uv.u1, uv.v1, shaded);
        PrimPushVertex2D(cx + halfW, cy - halfH, uv.u1, uv.v0, shaded);
        PrimEnd();
        if (z - kMarkerZStep > zFloor)
            z -= kMarkerZStep;
    }

void QuadWriter::DrawPolygon(std::span<const MapPoint> points, u32 color) {
  const size_t count = points.size();
  if (count < 3)
    return;
  const u32 shaded = ColorV::ScaleAlpha(color, alpha / 255.0f);
  // Each quad takes the next two edges of the fan. An odd remainder repeats
  // its last vertex and draws as a triangle.
  for (size_t i = 1; i + 1 < count; i += 2) {
    const MapPoint &a = points[i];
    const MapPoint &b = points[i + 1];
    const MapPoint &c = points[std::min(i + 2, count - 1)];
    PrimBegin(kTexturedQuad2D, z);
    PrimSetTexture(0, texture);
    PrimPushVertex2D(points[0].x, points[0].y, kSolidU, kSolidV, shaded);
    PrimPushVertex2D(a.x, a.y, kSolidU, kSolidV, shaded);
    PrimPushVertex2D(b.x, b.y, kSolidU, kSolidV, shaded);
    PrimPushVertex2D(c.x, c.y, kSolidU, kSolidV, shaded);
    PrimEnd();
    if (z - kMarkerZStep > zFloor)
      z -= kMarkerZStep;
  }
}

std::array<MapPoint, 4> ExitFootprint(const Exit &row) {
  const float c = std::cos(row.yaw);
  const float s = std::sin(row.yaw);
  const float xs[4] = {-row.halfX, -row.halfX, row.halfX, row.halfX};
  const float zs[4] = {-row.halfZ, row.halfZ, row.halfZ, -row.halfZ};
  std::array<MapPoint, 4> out;
  for (int i = 0; i < 4; ++i)
    out[i] = {row.x + xs[i] * c + zs[i] * s, row.z - xs[i] * s + zs[i] * c};
  return out;
}

void ClipPolygon(std::vector<MapPoint> &polygon, float nx, float ny,
                 float limit) {
  const size_t count = polygon.size();
  if (!count)
    return;
  std::vector<MapPoint> out;
  out.reserve(count + 1);
  for (size_t i = 0; i < count; ++i) {
    const MapPoint &a = polygon[i];
    const MapPoint &b = polygon[(i + 1) % count];
    const float da = a.x * nx + a.y * ny - limit;
    const float db = b.x * nx + b.y * ny - limit;
    if (da <= 0.0f)
      out.push_back(a);
    if ((da <= 0.0f) != (db <= 0.0f)) {
      const float t = da / (da - db);
      out.push_back({a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t});
    }
  }
  polygon = std::move(out);
}

void ClipToRect(std::vector<MapPoint> &polygon, float halfW, float halfH) {
  ClipPolygon(polygon, 1.0f, 0.0f, halfW);
  ClipPolygon(polygon, -1.0f, 0.0f, halfW);
  ClipPolygon(polygon, 0.0f, 1.0f, halfH);
  ClipPolygon(polygon, 0.0f, -1.0f, halfH);
}

void ClipToDisc(std::vector<MapPoint> &polygon, float radius) {
  for (int k = 0; k < kDiscSides; ++k) {
    const float angle =
        2.0f * std::numbers::pi_v<float> * static_cast<float>(k) / kDiscSides;
    ClipPolygon(polygon, std::cos(angle), std::sin(angle), radius);
  }
}

    rex::ui::Color DotColor(GimmickKind kind) {
        switch (kind) {
        case GimmickKind::Item:
            return kDotItem;
        case GimmickKind::Gold:
            return kDotGold;
        case GimmickKind::Medal:
            return kDotMedal;
        case GimmickKind::Param:
            return kDotParam;
        case GimmickKind::Heal:
            return kDotHeal;
        case GimmickKind::Grass:
            return kDotGrass;
        case GimmickKind::Barrier:
            return kDotBarrier;
        default:
            return kDotPlain;
        }
    }

    float AsymmetricPulse(float phase) {
        float u = std::fmod(phase, 1.0f);
        if (u < 0.0f)
            u += 1.0f;

        constexpr float kRiseEnd = 0.18f;
        constexpr float kFallEnd = 0.28f;

        if (u < kRiseEnd)
            return 0.5f - 0.5f * std::cos(u / kRiseEnd * std::numbers::pi_v<float>);
        if (u < kFallEnd)
            return 0.5f + 0.5f * std::cos((u - kRiseEnd) / (kFallEnd - kRiseEnd) * std::numbers::pi_v<float>);
        return 0.0f;
    }

    float MarkerPulse(const Marker &mk) {
        const float phase = CurrentPulseBasePhase();
        return AsymmetricPulse(phase + mk.x * kPulseSpreadX + mk.z * kPulseSpreadZ);
    }

    void DrawMarkerShape(QuadWriter &out, GimmickKind kind, float x, float y,
        float pulse, float halfSize) {
        const u32 flashAlpha = static_cast<u32>(pulse * 255.0f);
        const u32 baseAlpha = static_cast<u32>((1.0f - pulse) * 255.0f);
        const u32 white = kOpaqueWhite.ToARGB8() & kRgbMask;

        if (kind == GimmickKind::Chest) {
            if (const u32 tex = MapIcons::Get().Target().list.Texture(0)) {
                out.DrawIcon(tex, x, y, halfSize, halfSize, kUvWrpPnt);
                // The glow rides over the colored pip in white, so the flash reads as a
                // shine rather than a brighter chest.
                if (flashAlpha > kFaintAlpha)
                    out.DrawIcon(tex, x, y, halfSize, halfSize, kUvWrpPntGlow,
                        (flashAlpha << 24) | white);
                return;
            }
  } else if (const u32 tex = MapIcons::Get().Target03().list.Texture(0)) {
            const u32 baseColor = DotColor(kind).ToARGB8() & kRgbMask;
            if (baseAlpha > kFaintAlpha)
                out.DrawIcon(tex, x, y, halfSize, halfSize, kUvWrpHatenaSmall,
                    (baseAlpha << 24) | baseColor);
            if (flashAlpha > kFaintAlpha)
                out.DrawIcon(tex, x, y, halfSize, halfSize, kUvWrpHatenaLarge,
                    (flashAlpha << 24) | white);
            return;
        }

        // Neither sheet has resolved yet, so the plain dot stands in for the badge.
        const u32 color =
            (kind == GimmickKind::Chest ? kChestLid : DotColor(kind)).ToARGB8();
        out.Draw(x, y, halfSize * 0.6f, halfSize * 0.6f, false, color);
        out.Draw(x, y, halfSize * 0.6f, halfSize * 0.6f, true, color);
    }

bool MarkerVisible(const Marker &mk) { return mk.trackable && !mk.collected; }

} // namespace bd::engine