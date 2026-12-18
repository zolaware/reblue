/**
 * @file    engine/menus/map_markers.h
 * @brief   The marker swatches the area map screen and the field compass both
 *          draw.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 * @license     BSD 3-Clause - see LICENSE
 */
#pragma once

#include <array>
#include <cmath>
#include <numbers>
#include <span>
#include <vector>

#include <rex/ui/style.h>
#include <rex/types.h>

#include "engine/d2anime/anime_layout.h"
#include "engine/gmk/gimmicks.h"
#include "engine/graphics/guest_prim.h"
#include "engine/graphics/guest_texlist.h"

namespace bd::engine {

// Slots of the chrome texture holder as MiniMapTask__DrawWidget binds them: 1
// ring, 2 player arrow, 3 destination marker.
constexpr u32 kChromeArrow = 2;
constexpr u32 kChromeMarker = 3;

constexpr float kMarkerZ = 9.9f;
constexpr float kPlayerZ = 9.8f; // below the marker band, so it draws over it
constexpr float kMarkerSize = 20.0f; // as the compass draws the same arrow

constexpr u32 kTexturedQuad2D = 0x200001; // bdPrimDrawRect2D's own prim flags
// mm_entrance has a 7x7 block of opaque white here, with filtering margin, so
// a quad pinned to it takes its color entirely from the vertices.
constexpr float kSolidU = 0.609375f;
constexpr float kSolidV = 0.390625f;

// bdPrimEnd inserts into a z-sorted list by walking it, so a run of equal-z
// prims costs a pass over the run each. Stepping z per quad keeps that linear,
// within a band that stops short of the player.
constexpr float kMarkerZStep = 0.0001f;
constexpr float kMarkerZFloor = kPlayerZ + 0.01f;
constexpr float kSqrtHalf = std::numbers::sqrt2_v<float> / 2.0f;

constexpr rex::ui::Color kDotItem = rex::ui::Color::FromARGB8(0xFFFFD24Au);
constexpr rex::ui::Color kDotGold = rex::ui::Color::FromARGB8(0xFFFFA02Au);
constexpr rex::ui::Color kDotMedal = rex::ui::Color::FromARGB8(0xFF6FE0FFu);
constexpr rex::ui::Color kDotParam = rex::ui::Color::FromARGB8(0xFF7CE07Cu);
constexpr rex::ui::Color kDotHeal = rex::ui::Color::FromARGB8(0xFFFF8CC0u);
constexpr rex::ui::Color kDotGrass = rex::ui::Color::FromARGB8(0xFF9CD86Cu);
constexpr rex::ui::Color kDotPlain = rex::ui::Color::FromARGB8(0xFFB0B0B0u);
constexpr rex::ui::Color kChestLid = rex::ui::Color::FromARGB8(0xFFD8B44Au);
constexpr rex::ui::Color kDotBarrier = rex::ui::Color::FromARGB8(0xFFC08CFFu);
// Half alpha on the walk-in band lets the map art show through.
constexpr rex::ui::Color kExitBand = rex::ui::Color::FromARGB8(0x803C78FFu);
constexpr rex::ui::Color kExitDoor = rex::ui::Color::FromARGB8(0xFF3C78FFu);
constexpr float kExitDoorHalf = 5.0f;

constexpr rex::ui::Color kOpaqueWhite = rex::ui::colors::kWhite;

struct MapRotation {
  f32 cosA, sinA;

  static MapRotation FromDegrees(f32 degrees) {
    const f32 radians = degrees * (std::numbers::pi_v<f32> / 180.0f);
    return {std::cos(radians), std::sin(radians)};
  }

  void Turn(f32 x, f32 y, f32 &outX, f32 &outY) const {
    outX = x * cosA + y * sinA;
    outY = -x * sinA + y * cosA;
  }

  static f32 Heading(f32 mapDegrees, f32 yaw) {
    return mapDegrees * (std::numbers::pi_v<f32> / 180.0f) + yaw -
           std::numbers::pi_v<f32> / 2.0f;
  }
};

// The game's native world map icon sheets.
struct IconSheet {
  Texlist list;
  u32 texW;
  u32 texH;
};

class MapIcons {
public:
  static MapIcons &Get();

  IconSheet &Target() { return target_; }
  IconSheet &Target03() { return target03_; }

  // Polls the marker icon sheets once per engine frame. It cannot run from the
  // world map screen's own update: closing that screen sets bit 2 of its task
  // flags, and bdSceneTreeUpdate skips a task carrying it, so the screen is
  // asleep for the whole time the player is in the field.
  void Tick();

  // After the title unloaded. The next Tick loads both sheets again.
  void Reset();

private:
  MapIcons();

  IconSheet target_;
  IconSheet target03_;
};

// Matching the stock L_wrmap.csv marker dimensions.
constexpr float kMarkerHalf = 8.0f;        // 16x16 on the map
constexpr float kLegendMarkerHalf = 10.5f; // ~21x21 in the legend

rex::ui::Color DotColor(GimmickKind kind);

struct MapPoint {
  float x = 0.0f;
  float y = 0.0f;
};

// The ground corners of an exit in world x and z, turned by its yaw as
// XMMatrixRotationY turns a row vector.
std::array<MapPoint, 4> ExitFootprint(const Exit &row);

// Keeps the part of a convex polygon where nx * x + ny * y <= limit.
void ClipPolygon(std::vector<MapPoint> &polygon, float nx, float ny,
                 float limit);
void ClipToRect(std::vector<MapPoint> &polygon, float halfW, float halfH);
// Against a 16-sided polygon around the origin whose edges touch a circle of
// that radius.
void ClipToDisc(std::vector<MapPoint> &polygon, float radius);

// A run of quads at descending z, drawn through the engine's own 2D prim path.
// Caller must have bound the sheet with PrimSelectTexture.
struct QuadWriter {
  u32 texture = 0;
  float z = kMarkerZ;
  float zFloor = kMarkerZFloor;
  // Scales every color's own alpha, for the compass rim fade.
  u32 alpha = 255;

  // A solid quad, pinned to the sheet's opaque-white cell so its color comes
  // entirely from the vertices.
  void Draw(float cx, float cy, float halfW, float halfH, bool turned,
            u32 color);

  // One rect of an icon sheet, which brings a texture of its own rather than
  // the one the markers are pinned to, tinted by vertex color and alpha.
  void DrawIcon(u32 tex, float cx, float cy, float halfW, float halfH,
                const UVRect &uv, u32 color = kOpaqueWhite.ToARGB8());

  // A solid convex polygon in screen space, as a fan of quads.
  void DrawPolygon(std::span<const MapPoint> points, u32 color);
};

// A fast flash with a long rest: swell to 1.0 by 0.18, snap back by 0.28, then
// hold there so the base icon reads as steady.
float AsymmetricPulse(float phase);

// Where one marker stands in that flash this frame. Both maps draw the same
// markers, so both take their phase from here.
float MarkerPulse(const Marker &mk);

void DrawMarkerShape(QuadWriter &out, GimmickKind kind, float x, float y,
                     float pulse = 0.0f, float halfSize = kMarkerHalf);

// A marker is on the map only while it is still there to find.
bool MarkerVisible(const Marker &mk);

} // namespace bd::engine
