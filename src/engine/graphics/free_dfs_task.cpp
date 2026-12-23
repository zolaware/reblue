/**
 * @file    engine/graphics/free_dfs_task.cpp
 * @brief   The close-up talk window and its face frost between logic ticks.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/graphics/free_dfs_task.h"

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
#include "engine/script/script.h"
#include "engine/script/script_window.h"

namespace bd::engine {

namespace {

constexpr u32 kTalkViewId = 8;
constexpr u16 kChangeRect = 1;
constexpr u16 kChangeColor = 8;
constexpr u16 kChangeViewSize = 0x10;
constexpr f32 kFrostAlpha = 128.0f;
// The text box steps its fade by a tenth. Its first closing tick covers two of
// them here, and anything further is a cut.
constexpr f32 kMaxFadeStep = 0.25f;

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
  /* 0x1F4 */ u8 _pad1F4[0x22C - 0x1F4];
  /* 0x22C */ CloseUpQuad quad;
  /* 0x240 */ u8 _pad240[0x2C4 - 0x240];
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
static_assert(offsetof(FreeDfsTask_t, quad) == 0x22C);
static_assert(offsetof(FreeDfsTask_t, active) == 0x2C4);
static_assert(offsetof(FreeDfsTask_t, dying) == 0x2C8);
static_assert(offsetof(FreeDfsTask_t, changes) == 0x2CC);
static_assert(offsetof(FreeDfsTask_t, outlined) == 0x2D0);
REX_STATIC_ASSERT_SIZE(FreeDfsTask_t, 0x2D8);

u32 WithAlpha(u32 color, f32 alpha) {
  return (static_cast<u32>(alpha) << 24) | (color & 0xFFFFFF);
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
};

namespace {

std::optional<FreeDfsTask::HostState> g_host;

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
