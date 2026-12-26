/**
 * @file    engine/menus/minimap_compass.cpp
 * @brief   The area map's markers drawn on the field compass, through the
 *          compass widget's own transform.
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 * @license     BSD 3-Clause - see LICENSE
 */
#include <cmath>
#include <numbers>
#include <string>
#include <vector>

#include <rex/ui/style.h>
#include <rex/ppc/hook.h>
#include <rex/types.h>

#include "core/mem.h"
#include "engine/chara/chara.h"
#include "engine/chara/field_player_entity.h"
#include "engine/game/game.h"
#include "engine/gmk/gimmicks.h"
#include "engine/graphics/interp_track.h"
#include "engine/graphics/tick_step.h"
#include "engine/hud/design_canvas.h"
#include "engine/hud/hud_fade.h"
#include "engine/map/mini_map_task.h"
#include "engine/menus/map_markers.h"
#include "core/cvar_table.h"
#include "engine/script/script.h"
#include "engine/script/script_man_task.h"
#include "engine/script/stage_record.h"
#include "engine/settings/settings.h"

REX_IMPORT(__imp__MiniMapTask__DrawWidget, DrawMiniMapWidget, void(u32));

namespace bd::engine {

namespace {

// The compass widget, as MiniMapTask__DrawWidget lays it out: a 256-wide
// masked crop centered at 1120,588 with the player pinned to its center. A
// marker's screen offset is its world delta over MapScale, times TexSize over
// DispSize, times the 128 half-width. Its own destination marker hides past 70
// widget pixels, fading over the last tenth, and ours keep its numbers so
// nothing pops at a different rim.
constexpr float kCompassX = 1120.0f;
constexpr float kCompassY = 588.0f;
constexpr float kCompassHalf = 128.0f;
constexpr float kCompassCull = 70.0f;
constexpr float kCompassFade = 0.9f;
// In front of the widget's own 20.1 band, stepping down toward the redrawn
// arrow.
constexpr float kCompassMarkerZ = 20.098f;
constexpr float kCompassMarkerZFloor = 20.09f;
constexpr float kCompassArrowZ = 20.088f;
constexpr rex::ui::Color kCompassArrowColor = rex::ui::Color::FromARGB8(0xB0FFFFFFu);
// The widget stands down on the maps past this id, and so do the markers.
constexpr u32 kCompassChapterCap = 1810;
// A marker this close to the center can stand on the arrow, which earns the
// arrow a second draw on top, the way the area map keeps the player above its
// dots.
constexpr float kArrowCover = 18.0f;
constexpr int kMarkerRefreshFrames = 30;

// The area map's markers on the field compass, through the compass widget's
// own transform.
class MiniMapMarkers {
public:
  static MiniMapMarkers &Get() {
    static MiniMapMarkers m;
    return m;
  }

  void Draw(const MiniMapTask &miniMap);

private:
  std::string stem_;
  std::vector<Marker> markers_;
  std::vector<Exit> exits_;
  int refresh_ = 0;
};

// True when the convex polygon holds the origin. The arrow stands there.
bool HoldsOrigin(const std::vector<MapPoint> &polygon) {
  const size_t count = polygon.size();
  if (count < 3)
    return false;
  bool below = false;
  bool above = false;
  for (size_t i = 0; i < count; ++i) {
    const MapPoint &a = polygon[i];
    const MapPoint &b = polygon[(i + 1) % count];
    const float cross = a.x * b.y - a.y * b.x;
    below = below || cross < 0.0f;
    above = above || cross > 0.0f;
  }
  return !(below && above);
}

void MiniMapMarkers::Draw(const MiniMapTask &miniMap) {
  const bool showMarkers = bd::cvars::Get().map_gimmick_markers.Get();
  const bool showExits = bd::cvars::Get().map_exit_markers.Get();
  if (!showMarkers && !showExits)
    return;
  // The widget under these already faded through its own hooks.
  const float fade = HudFade::Get().Alpha();
  if (fade <= 0.0f)
    return;
  const ScriptManTask root = Game::Get().ScriptManTask();
  if (root.Chapter() >= kCompassChapterCap)
    return;
  const MiniMapDB db = miniMap.Floor();
  if (!db.Ready())
    return;
  const Player leader = Game::Get().FieldPlayerEntity().Leader().Chara();
  if (!leader)
    return;

  // Chests open, points get taken and exits open or close with the story
  // while the compass is up. The cache follows the stage and refreshes on a
  // short cadence rather than once.
  const std::string stem = root.Script().Name();
  if (stem != stem_ || --refresh_ <= 0) {
    stem_ = stem;
    refresh_ = kMarkerRefreshFrames;
    markers_ = showMarkers ? Gimmicks::Get().Markers(stem_)
                           : std::vector<Marker>();
    exits_ = showExits ? Gimmicks::Get().Exits(stem_) : std::vector<Exit>();
  }
  if (markers_.empty() && exits_.empty())
    return;

  if (db.DispW() <= 0.0f || db.DispH() <= 0.0f)
    return;
  const Vec3 player = leader.Position();

  const MapRotation rotation =
      MapRotation::FromDegrees(db.TexRot() + db.OffsetRot());
  const float spanX = db.TexW() / db.DispW() * kCompassHalf / db.ScaleX();
  const float spanY = db.TexH() / db.DispH() * kCompassHalf / db.ScaleZ();

  const float compassX = kCompassX + DesignCanvas::OverscanX();
  const float compassY = kCompassY + DesignCanvas::OverscanY();

  PrimSelectTexture(kChromeMarker, miniMap.ChromeTexAddress());
  const auto *prim = mem::at<VisualPrim_t>(PrimState());
  const u32 shapeTex = prim ? u32(prim->texture) : 0;
  QuadWriter quads{shapeTex, kCompassMarkerZ, kCompassMarkerZFloor};

  const auto rimAlpha = [fade](float dist) {
    const float t = dist / kCompassCull;
    const float rim =
        t < kCompassFade ? 1.0f
                         : 1.0f - (t - kCompassFade) / (1.0f - kCompassFade);
    return u32(rim * fade * 255.0f);
  };

  bool onArrow = false;
  // Drawn first so the markers cover them.
  for (const Exit &row : exits_) {
    if (row.kind == ExitKind::Confirm) {
      const float dx = (row.x - player[0]) * spanX;
      const float dy = (row.z - player[2]) * spanY;
      const float dist = std::sqrt(dx * dx + dy * dy);
      if (dist >= kCompassCull)
        continue;
      quads.alpha = rimAlpha(dist);
      onArrow = onArrow || dist < kArrowCover;
      float turnedX = 0.0f;
      float turnedY = 0.0f;
      rotation.Turn(dx, dy, turnedX, turnedY);
      quads.Draw(compassX + turnedX, compassY + turnedY, kExitDoorHalf,
                 kExitDoorHalf, true, kExitDoor.ToARGB8());
      continue;
    }

    std::vector<MapPoint> polygon;
    for (const MapPoint &corner : ExitFootprint(row))
      polygon.push_back({(corner.x - player[0]) * spanX,
                         (corner.y - player[2]) * spanY});
    ClipToDisc(polygon, kCompassCull);
    if (polygon.size() < 3)
      continue;
    onArrow = onArrow || HoldsOrigin(polygon);
    for (MapPoint &point : polygon) {
      float turnedX = 0.0f;
      float turnedY = 0.0f;
      rotation.Turn(point.x, point.y, turnedX, turnedY);
      point = {compassX + turnedX, compassY + turnedY};
    }
    quads.alpha = u32(fade * 255.0f);
    quads.DrawPolygon(polygon, kExitBand.ToARGB8());
  }

  for (const Marker &mk : markers_) {
    if (!MarkerVisible(mk))
      continue;
    const float dx = (mk.x - player[0]) * spanX;
    const float dy = (mk.z - player[2]) * spanY;
    const float dist = std::sqrt(dx * dx + dy * dy);
    if (dist >= kCompassCull)
      continue;
    quads.alpha = rimAlpha(dist);
    onArrow = onArrow || dist < kArrowCover;

    float turnedX = 0.0f;
    float turnedY = 0.0f;
    rotation.Turn(dx, dy, turnedX, turnedY);
    DrawMarkerShape(quads, mk.kind, compassX + turnedX, compassY + turnedY,
                    MarkerPulse(mk), kMarkerHalf);
  }

  if (!onArrow)
    return;
  const float heading =
      MapRotation::Heading(db.TexRot() + db.PlyRot(), leader.Rotation()[1]);
  PrimSelectTexture(kChromeArrow, miniMap.ChromeTexAddress());
  const u32 arrow = vColor::ScaleAlpha(kCompassArrowColor.ToARGB8(), fade);
  PrimDrawRectRotated(compassX, compassY, kCompassArrowZ, kMarkerSize,
                      kMarkerSize, heading, arrow);
}

// Where the leader stands and faces, which the map, the arrow and the markers
// are all drawn from: position x and z, and the yaw.
constexpr size_t kLeaderYaw = 2;
TickStep<3> g_leaderStep;
u32 g_leader = 0;

GuestFloats<3> LeaderFields(Chara_t &leader) {
  return {&leader.position[0], &leader.position[2], &leader.rotation[1]};
}

void SampleLeader(u32 address, const TickStep<3>::Values &live) {
  const bool changed = address != g_leader;
  g_leader = address;
  TickStep<3> &step = g_leaderStep;
  if (!step.Sample(live))
    return;
  const f32 dx = step.to[0] - step.from[0];
  const f32 dz = step.to[1] - step.from[1];
  if (changed || !(dx * dx + dz * dz <= kCutDistance * kCutDistance)) {
    step.Snap();
    return;
  }
  // Turns the short way round.
  constexpr f32 kTurn = 2.0f * std::numbers::pi_v<f32>;
  f32 &yaw = step.from[kLeaderYaw];
  yaw += std::round((step.to[kLeaderYaw] - yaw) / kTurn) * kTurn;
}

} // namespace

} // namespace bd::engine

void MiniMapTask__DrawWidget_hook(u32 taskVA) {
  const bd::engine::MiniMapTask miniMap(taskVA);
  if (!bd::cvars::Get().show_custom_minimaps.Get()) {
    const auto area = static_cast<bd::engine::AreaCategory>(miniMap.Category());
    if (area == bd::engine::AreaCategory::Bg ||
        area == bd::engine::AreaCategory::Bi)
      return;
  }
  const auto draw = [&] {
    DrawMiniMapWidget(taskVA);
    bd::engine::MiniMapMarkers::Get().Draw(miniMap);
  };
  const u32 address = bd::engine::Game::Get()
                          .FieldPlayerEntity()
                          .Leader()
                          .Chara()
                          .Address();
  auto *leader = bd::mem::at<bd::engine::Chara_t>(address);
  if (!leader) {
    draw();
    return;
  }
  // The floor is picked from the lent x and z too, to match the map.
  const auto fields = bd::engine::LeaderFields(*leader);
  bd::engine::SampleLeader(address, bd::engine::LoadFloats(fields));
  const bd::engine::DrawLoan<3> loan(fields, bd::engine::g_leaderStep);
  draw();
}
REX_HOOK(MiniMapTask__DrawWidget, MiniMapTask__DrawWidget_hook);
