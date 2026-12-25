/**
 * @file    engine/graphics/free_dfs_task.cpp
 * @brief   The close-up windows, the talk window's face frost and the battle's
 *          dissolves between logic ticks.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/graphics/free_dfs_task.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>

#include <rex/ppc/context.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "core/mem.h"
#include "engine/graphics/frame_clock.h"
#include "engine/graphics/guest_prim.h"
#include "engine/graphics/tick_step.h"
#include "engine/script/script.h"
#include "engine/script/script_window.h"
#include "engine/state_layout.h"
#include "gpu/output.h"

namespace bd::engine {

namespace addr {
REX_GUEST_GLOBAL(be_u32, kBattleXscaFade, 0x82DC9990); // BattleXscaFadeTask
} // namespace addr

namespace {

constexpr u32 kTalkViewId = 8;
constexpr u32 kActEv05ViewId = 1;
constexpr u16 kChangeRect = 1; // or the corners of an outlined window
constexpr u16 kChangeColor = 8;
constexpr u16 kChangeViewSize = 0x10;
constexpr f32 kFrostAlpha = 128.0f;
// The text box steps its fade by a tenth. Its first closing tick covers two of
// them here, and anything further is a cut.
constexpr f32 kMaxFadeStep = 0.25f;
// BattleCameraTask's own window, the slanted close-up of the acting character.
constexpr u32 kBattleCloseUp = 0x98;

struct CloseUpRect {
  be_f32 x;
  be_f32 y;
  be_f32 width;
  be_f32 height;
};

struct CloseUpQuad {
  be_u32 color;
  CloseUpRect rect;
};

struct FreeDfsTask_t {
  /* 0x000 */ Task_t base;
  /* 0x068 */ u8 _pad068[0x074 - 0x068];
  /* 0x074 */ CloseUpRect fullRect;
  /* 0x084 */ u8 _pad084[0x1E8 - 0x084];
  /* 0x1E8 */ be_u32 viewId;
  /* 0x1EC */ be_f32 viewWidth; // the size its picture is rendered at
  /* 0x1F0 */ be_f32 viewHeight;
  /* 0x1F4 */ u8 _pad1F4[0x224 - 0x1F4];
  /* 0x224 */ be_u32 hidden;
  /* 0x228 */ u8 _pad228[0x04];
  /* 0x22C */ CloseUpQuad quad;
  /* 0x240 */ u8 _pad240[0x250 - 0x240];
  /* 0x250 */ CloseUpOutline outline;
  /* 0x2A0 */ u8 _pad2A0[0x2C4 - 0x2A0];
  /* 0x2C4 */ be_u32 active;
  /* 0x2C8 */ be_u32 dying;
  /* 0x2CC */ be_u16 changes; // what Draw still has to hand to the camera view
  /* 0x2CE */ u8 _pad2CE[0x02];
  /* 0x2D0 */ be_u32 outlined;
  /* 0x2D4 */ u8 _pad2D4[0x04];
};
static_assert(offsetof(FreeDfsTask_t, fullRect) == 0x074);
static_assert(offsetof(FreeDfsTask_t, viewId) == 0x1E8);
static_assert(offsetof(FreeDfsTask_t, viewWidth) == 0x1EC);
static_assert(offsetof(FreeDfsTask_t, viewHeight) == 0x1F0);
static_assert(offsetof(FreeDfsTask_t, hidden) == 0x224);
static_assert(offsetof(FreeDfsTask_t, quad) == 0x22C);
static_assert(offsetof(FreeDfsTask_t, outline) == 0x250);
static_assert(offsetof(FreeDfsTask_t, active) == 0x2C4);
static_assert(offsetof(FreeDfsTask_t, dying) == 0x2C8);
static_assert(offsetof(FreeDfsTask_t, changes) == 0x2CC);
static_assert(offsetof(FreeDfsTask_t, outlined) == 0x2D0);
REX_STATIC_ASSERT_SIZE(FreeDfsTask_t, 0x2D8);

// Dissolves from one battle camera shot to the next: its window shows the old
// shot over the new one.
struct BattleXscaFadeTask_t {
  /* 0x00 */ Task_t base;
  /* 0x68 */ be_u32 window;
  /* 0x6C */ be_f32 remaining; // in ticks
  /* 0x70 */ be_f32 total;
  /* 0x74 */ u8 _pad74[0x04];
};
static_assert(offsetof(BattleXscaFadeTask_t, window) == 0x68);
static_assert(offsetof(BattleXscaFadeTask_t, remaining) == 0x6C);
static_assert(offsetof(BattleXscaFadeTask_t, total) == 0x70);
REX_STATIC_ASSERT_SIZE(BattleXscaFadeTask_t, 0x78);

u32 WithAlpha(u32 color, f32 alpha) {
  return (static_cast<u32>(alpha) << 24) | (color & 0xFFFFFF);
}

f32 AlphaOf(u32 color) { return static_cast<f32>(color >> 24); }

// The dissolve the window belongs to, null for any other window.
const BattleXscaFadeTask_t *DissolveOf(u32 task) {
  const u32 owner = mem::global_load(addr::kBattleXscaFade);
  const auto *dissolve =
      owner ? mem::try_at<const BattleXscaFadeTask_t>(owner) : nullptr;
  return dissolve && dissolve->window == task ? dissolve : nullptr;
}

// The dissolve counts down after it has written the window's alpha, so the
// alpha of the next tick is already known.
f32 NextAlpha(const BattleXscaFadeTask_t &dissolve) {
  const f32 total = dissolve.total;
  return total > 0.0f
             ? std::clamp(dissolve.remaining / total, 0.0f, 1.0f) * 255.0f
             : 0.0f;
}

bool IsBattleCloseUp(u32 task) {
  return mem::try_field<u32>(mem::global_load(addr::kBattleCameraCtl),
                             kBattleCloseUp) == task;
}

// What a window moves in one tick: its alpha, then its rectangle, or the four
// corners when it is outlined.
using WindowStep = TickStep<9>;

WindowStep::Values ValuesOf(const FreeDfsTask_t &window) {
  if (!window.outlined) {
    const CloseUpRect &rect = window.quad.rect;
    return {AlphaOf(window.quad.color), rect.x, rect.y, rect.width,
            rect.height};
  }
  const auto &p = window.outline.points;
  return {AlphaOf(p[0].color), p[0].x, p[0].y, p[1].x, p[1].y,
          p[2].x,              p[2].y, p[3].x, p[3].y};
}

// The part of the picture each corner shows. The picture covers the box around
// the corners, as far as that lies on the canvas.
void FitPicture(CloseUpOutline &outline) {
  f32 left = gpu::kDesignCanvasWidth;
  f32 top = gpu::kDesignCanvasHeight;
  f32 right = 0.0f;
  f32 bottom = 0.0f;
  for (const BdPrim2DVertex &p : outline.points) {
    left = std::min(left, f32(p.x));
    top = std::min(top, f32(p.y));
    right = std::max(right, f32(p.x));
    bottom = std::max(bottom, f32(p.y));
  }
  left = std::max(left, 0.0f);
  top = std::max(top, 0.0f);
  right = std::min(right, gpu::kDesignCanvasWidth);
  bottom = std::min(bottom, gpu::kDesignCanvasHeight);
  if (right <= left || bottom <= top)
    return;
  for (BdPrim2DVertex &p : outline.points) {
    p.u = (p.x - left) / (right - left);
    p.v = (p.y - top) / (bottom - top);
  }
}

void Show(FreeDfsTask_t &window, const WindowStep::Values &values) {
  if (!window.outlined) {
    window.quad.color = WithAlpha(window.quad.color, values[0]);
    window.quad.rect = {values[1], values[2], values[3], values[4]};
    return;
  }
  for (size_t i = 0; i < 4; ++i) {
    BdPrim2DVertex &p = window.outline.points[i];
    p.x = values[1 + i * 2];
    p.y = values[2 + i * 2];
    p.color = WithAlpha(p.color, values[0]);
  }
  FitPicture(window.outline);
}

// The game renders the picture at the size of the box around the corners, which
// sharpens it in steps while the window grows. Render it at its open size until
// the window outgrows that, and then at full size. Both shapes in cam_fix.csv
// open to 420 x 420, which the game rounds up to 512 x 432. ActEv07's window
// rounds up to the same, ActEv05's to 512 x 504.
void HoldViewSize(FreeDfsTask_t &window) {
  const f32 openHeight = window.viewId == kActEv05ViewId ? 504.0f : 432.0f;
  const bool fits =
      window.viewWidth <= 512.0f && window.viewHeight <= openHeight;
  window.viewWidth = fits ? 512.0f : gpu::kDesignCanvasWidth;
  window.viewHeight = fits ? openHeight : gpu::kDesignCanvasHeight;
}

// On the first draw of a tick, while the window still has its changes pending.
void TakeStep(WindowStep &step, const FreeDfsTask_t &window,
              const BattleXscaFadeTask_t *dissolve) {
  WindowStep::Values live = ValuesOf(window);
  const f32 shown = live[0];
  if (dissolve)
    live[0] = NextAlpha(*dissolve);
  step.Sample(live);
  // Runs from this tick's alpha to the next one's, so a new dissolve starts
  // opaque at once.
  if (dissolve && (window.changes & kChangeColor))
    step.from[0] = shown;
}

// The text box the window belongs to, null for a window that is not the talk
// window or is on its way out.
const ScriptWindow_t *TalkTextBox(u32 task, const FreeDfsTask_t &window) {
  if (window.viewId != kTalkViewId || window.outlined || !window.active ||
      window.dying)
    return nullptr;
  const Script script(Task(task).Parent().Address());
  return script.CloseUp() == task
             ? mem::try_at<const ScriptWindow_t>(script.TextBox())
             : nullptr;
}

// The script copies the text box's fade into the window before the text box
// steps it, so the value the window takes next tick is already known and each
// tick runs towards it.
class TalkFade {
public:
  // The fade to draw this frame at, one when the window is fully open.
  f32 Now(const FreeDfsTask_t &window, const ScriptWindow_t &textBox) {
    if (tick_ != TickCount())
      Step(window, textBox);
    return std::lerp(from_, to_, Alpha());
  }

  CloseUpQuad QuadAt(const FreeDfsTask_t &window, f32 fade) const {
    CloseUpQuad quad = window.quad;
    quad.color = WithAlpha(quad.color, fade * 255.0f);
    if (zooming_) {
      const CloseUpRect &full = window.fullRect;
      const f32 width = full.width;
      const f32 height = full.height;
      quad.rect.x = full.x + width * (1.0f - fade) * 0.5f;
      quad.rect.y = full.y + height * (1.0f - fade) * 0.5f;
      quad.rect.width = width * fade;
      quad.rect.height = height * fade;
    }
    return quad;
  }

private:
  void Step(const FreeDfsTask_t &window, const ScriptWindow_t &textBox) {
    const u64 tick = TickCount();
    const u64 uid = window.base.taskUID;
    const f32 shown = static_cast<f32>(u32(window.quad.color) >> 24) / 255.0f;
    const bool follows = uid_ == uid && tick_ + 1 == tick;
    from_ = follows ? to_ : shown;
    uid_ = uid;
    tick_ = tick;
    // A tick the script left the window alone moves nothing, even while the
    // text box fades.
    if (!(window.changes & kChangeColor)) {
      to_ = from_;
      return;
    }
    const ScriptWindowState state = textBox.state;
    zooming_ = state != ScriptWindowState::Closing &&
               state != ScriptWindowState::Hidden;
    to_ = textBox.fade;
    if (std::abs(to_ - from_) > kMaxFadeStep)
      from_ = to_ = shown;
  }

  u64 uid_ = 0;
  u64 tick_ = ~0ull;
  f32 from_ = 1.0f;
  f32 to_ = 1.0f;
  // Opening grows the window from its center. Closing only fades it.
  bool zooming_ = false;
};

// The frost Script__Update draws over a close-up face once per tick. With
// interpolation on, the talk window draws it on every frame instead.
struct Frost {
  u64 tick = ~0ull;
  u32 color = 0;
  u32 texObjEA = 0;

  void Draw(const CloseUpRect &rect, f32 fade) const {
    if (tick != TickCount() || !texObjEA)
      return;
    PrimSelectTexture(0, texObjEA);
    PrimDrawRect2D(f32(rect.x), f32(rect.y), 1.0, f32(rect.width),
                   f32(rect.height), WithAlpha(color, fade * kFrostAlpha));
  }
};

} // namespace

struct FreeDfsTask::HostState {
  Frost frost;
  TalkFade talk;
  TickSteps<std::tuple_size_v<WindowStep::Values>> windows; // by task UID
};

namespace {

std::optional<FreeDfsTask::HostState> g_host;

// Draws a window between ticks for the length of one draw. The game steps on
// from the values in the window, so they have to come back.
class WindowLoan {
public:
  WindowLoan(u32 task, FreeDfsTask_t *window) {
    if (!window || window->hidden)
      return;
    const BattleXscaFadeTask_t *dissolve = DissolveOf(task);
    // The battle cuts its other windows in ways of their own.
    if (!dissolve && !IsBattleCloseUp(task) &&
        mem::global_load(addr::kBattleCameraCtl))
      return;
    if (window->outlined && (window->changes & kChangeViewSize))
      HoldViewSize(*window);
    WindowStep &step = g_host->windows.At(window->base.taskUID);
    // The camera view keeps what the last draw gave it, so the step of the last
    // tick still has to reach its end.
    const bool settling = step.from != step.to;
    if (step.tick != TickCount())
      TakeStep(step, *window, dissolve);
    if (!settling && step.from == step.to)
      return;
    window_ = window;
    quad_ = window->quad;
    outline_ = window->outline;
    Show(*window, step.Now());
    // The rectangle and the corners carry their color along. A dissolve hands
    // over only that, since its rectangle has another depth than the camera
    // view.
    window->changes = window->changes | (dissolve ? kChangeColor : kChangeRect);
  }

  ~WindowLoan() {
    if (!window_)
      return;
    window_->quad = quad_;
    window_->outline = outline_;
  }

  WindowLoan(const WindowLoan &) = delete;
  WindowLoan &operator=(const WindowLoan &) = delete;

private:
  FreeDfsTask_t *window_ = nullptr; // null when it is drawn as it is
  CloseUpQuad quad_;
  CloseUpOutline outline_;
};

} // namespace

void FreeDfsTask::AttachTitle() { g_host.emplace(); }

void FreeDfsTask::DetachTitle() { g_host.reset(); }

} // namespace bd::engine

REX_MIDASM_HOOK(bdFaceFrostCaptureHook, (PPCRegister &color, u32 texObj)) {
  if (!bd::engine::InterpolationActive())
    return;
  bd::engine::g_host->frost = {.tick = bd::engine::TickCount(),
                               .color = color.u32,
                               .texObjEA = texObj};
  // Clear, so that only the talk window's own draw shows it.
  color.u32 &= 0xFFFFFF;
}
REX_MIDASM_AT(bdFaceFrostCaptureHook, kbdFaceFrostCaptureHook, before, r8, r30);

REX_DETOUR(FreeDfsTask__Draw, void, (u32 task)) {
  auto *window = bd::engine::InterpolationActive()
                     ? bd::mem::try_at<bd::engine::FreeDfsTask_t>(task)
                     : nullptr;
  const bd::engine::ScriptWindow_t *textBox =
      window ? bd::engine::TalkTextBox(task, *window) : nullptr;
  if (!textBox) {
    const bd::engine::WindowLoan loan(task, window);
    original(task);
    return;
  }
  bd::engine::TalkFade &talk = bd::engine::g_host->talk;
  const f32 fade = talk.Now(*window, *textBox);
  const bd::engine::CloseUpQuad held = window->quad;
  window->quad = talk.QuadAt(*window, fade);
  // The rectangle carries the color with it, so nothing pending is lost.
  window->changes = window->changes | bd::engine::kChangeRect;
  // The script renders the picture larger on every tick of the opening, which
  // sharpens it in steps. Render it at its open size from the start.
  if (window->changes & bd::engine::kChangeViewSize) {
    window->viewWidth = window->fullRect.width;
    window->viewHeight = window->fullRect.height;
  }
  original(task);
  bd::engine::g_host->frost.Draw(window->quad.rect, fade);
  window->quad = held;
}
