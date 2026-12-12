#include "engine/input/button_map.h"

#include <algorithm>
#include <chrono>

#include <rex/ppc/hook.h>
#include <rex/memory.h>
#include <rex/ppc/midasm.h>
#include <rex/kernel/title_runtime.h>
#include <rex/kernel/heap.h>

#include "core/logging.h"
#include "core/mem.h"
#include "engine/input/binding_registry.h"
#include "gpu/gpu.h"
#include "platform/platform.h"

namespace bd::engine {

namespace addr {
inline constexpr u32 kTypeRows = 0x8205D798;
inline constexpr u32 kMechatRows = 0x8205D888;
inline constexpr u32 kButtonMasks = 0x82062808;
} // namespace addr

namespace {

constexpr int kGeneralSlots = 15;
constexpr int kMechatSlots = 9;
constexpr u32 kRowAlign = 16;

constexpr int kMechatRowCount = 4;

constexpr int kUnboundId = 24;
constexpr int kFirstSpareId = 25;
constexpr int kIdEnd = 32;

// One control type's button ids, a row of addr::kTypeRows.
struct GeneralRow_t {
  be_u32 id[kGeneralSlots];
};
REX_STATIC_ASSERT_SIZE(GeneralRow_t, 0x3C);

// One row of addr::kMechatRows.
struct MechatRow_t {
  be_u32 id[kMechatSlots];
};
REX_STATIC_ASSERT_SIZE(MechatRow_t, 0x24);

// The pad button mask of each button id, at addr::kButtonMasks.
struct ButtonMasks_t {
  be_u32 mask[kIdEnd];
};

constexpr int kRightStickSlot = 14;

constexpr int kMechatAimXSlot = 7;
constexpr int kMechatAimYSlot = 8;

constexpr u32 kAimAxisBase = 0;

struct PinnedId {
  Action action;
  int id;
};

constexpr PinnedId kDpadIds[] = {
    {Action::NavUp, 0},
    {Action::NavDown, 1},
    {Action::NavLeft, 2},
    {Action::NavRight, 3},
};

using Clock = std::chrono::steady_clock;
constexpr auto kInstallRetry = std::chrono::seconds(1);
Clock::time_point g_nextInstall{};

rex::log::OncePerKey<1> g_warnedNoMemory;
rex::log::OncePerKey<1> g_warnedNoFreeId;
bool g_imageWritable = false;

u32 g_shippedMechat[kMechatSlots] = {};
bool g_haveShippedMechat = false;

const u32 *ShippedMechat() {
  if (g_haveShippedMechat)
    return g_shippedMechat;
  const auto *row = mem::try_at<const MechatRow_t>(addr::kMechatRows);
  if (!row)
    return nullptr;
  for (int slot = 0; slot < kMechatSlots; ++slot)
    g_shippedMechat[slot] = static_cast<u32>(row->id[slot]);
  g_haveShippedMechat = true;
  return g_shippedMechat;
}

bool MakeWritable(u32 va, u32 size) {
  rex::kernel::GuestMemory *memory = REX_GUEST_MEMORY();
  return memory && memory->Protect(va, size, rex::kernel::GuestProtect::kReadWrite);
}

bool NeedsId(Action action) {
  const ActionDesc &desc = Describe(action);
  return desc.kind == ActionKind::Mapped && desc.axis == AxisPair::None;
}

Action Owner(const int (&id)[kActionCount], int wanted, Action except) {
  for (int i = 0; i < kActionCount; ++i) {
    const auto action = static_cast<Action>(i);
    if (action != except && id[i] == wanted)
      return action;
  }
  return Action::Count;
}

bool SameSources(Action a, Action b) {
  return std::ranges::equal(Bindings::Get().Sources(a),
                            Bindings::Get().Sources(b));
}

bool NeverLiveTogether(Action a, Action b) {
  return (Describe(a).owners & Describe(b).owners) == 0;
}

bool Clashes(const int (&id)[kActionCount], int wanted, Action action) {
  for (int i = 0; i < kActionCount; ++i) {
    const auto other = static_cast<Action>(i);
    if (other == action || id[i] != wanted)
      continue;
    if (!NeverLiveTogether(action, other) && !SameSources(action, other))
      return true;
  }
  return false;
}

void Assign(int (&id)[kActionCount]) {
  for (int i = 0; i < kActionCount; ++i)
    id[i] = -1;

  for (int i = 0; i < kActionCount; ++i) {
    const auto action = static_cast<Action>(i);
    if (NeedsId(action) && Describe(action).fixedId >= 0)
      id[i] = Describe(action).fixedId;
  }
  for (const PinnedId &pinned : kDpadIds)
    id[static_cast<int>(pinned.action)] = pinned.id;

  for (int i = 0; i < kActionCount; ++i) {
    const auto action = static_cast<Action>(i);
    if (id[i] >= 0 || !NeedsId(action))
      continue;
    const int shipped = ButtonMap::ShippedId(action, 0);
    if (shipped >= 0 && !Clashes(id, shipped, action)) {
      id[i] = shipped;
      continue;
    }
    for (int spare = kFirstSpareId; spare < kIdEnd; ++spare) {
      if (Owner(id, spare, action) == Action::Count) {
        id[i] = spare;
        break;
      }
    }
    if (id[i] < 0)
      REXBD_WARN_ONCE(g_warnedNoFreeId, 0,
                      "input no free button id left for {}", ToString(action));
  }
}

void BuildRows(const int (&id)[kActionCount], u32 (&general)[kGeneralSlots],
               u32 (&mechat)[kMechatSlots]) {
  for (u32 &value : general)
    value = u32(kUnboundId);
  general[kRightStickSlot] = 0;
  for (u32 &value : mechat)
    value = u32(kUnboundId);

  for (int i = 0; i < kActionCount; ++i) {
    const auto action = static_cast<Action>(i);
    const ActionDesc &desc = Describe(action);
    if (id[i] < 0 || desc.slot < 0 || !NeedsId(action))
      continue;
    if (desc.context == ActionContext::Mechat) {
      if (desc.slot < kMechatSlots)
        mechat[desc.slot] = u32(id[i]);
    } else if (desc.slot < kGeneralSlots) {
      general[desc.slot] = u32(id[i]);
    }
  }

  mechat[kMechatAimXSlot] = kAimAxisBase;
  mechat[kMechatAimYSlot] = kAimAxisBase + 1;
}

bool TitleLaunched() {
  const rex::kernel::TitleRuntime *title = REX_RUNTIME();
  return title && title->IsRunning();
}

} // namespace

ButtonMap &ButtonMap::Get() {
  static ButtonMap s;
  return s;
}

int ButtonMap::ShippedId(Action action, int controlType) {
  const ActionDesc &desc = Describe(action);
  const bool mechat = desc.context == ActionContext::Mechat;
  const int slots = mechat ? kMechatSlots : kGeneralSlots;
  if (desc.slot < 0 || desc.slot >= slots)
    return -1;
  u32 value = 0;
  if (mechat) {
    const u32 *row = ShippedMechat();
    if (!row)
      return -1;
    value = row[desc.slot];
  } else {
    if (controlType < 0 || controlType >= kControlTypes)
      return -1;
    const auto *row = mem::try_at<const GeneralRow_t>(
        addr::kTypeRows + u32(controlType) * u32(sizeof(GeneralRow_t)));
    if (!row)
      return -1;
    value = static_cast<u32>(row->id[desc.slot]);
  }
  return value < u32(kUnboundId) ? static_cast<int>(value) : -1;
}

void ButtonMap::Rebuild() {
  Bindings::Get().Migrate();
  const u32 generation = Bindings::Get().Generation();
  if (generation == generation_ && installed_)
    return;
  if (!TitleLaunched())
    return;
  const Clock::time_point now = Clock::now();
  if (generation == generation_ && now < g_nextInstall)
    return;
  g_nextInstall = now + kInstallRetry;
  Assign(id_);
  generation_ = generation;
  Install();
}

void ButtonMap::Reset() {
  for (int &id : id_)
    id = 0;
  rowVA_ = 0;
  generation_ = kNoGeneration;
  installed_ = false;
  g_nextInstall = {};
  g_imageWritable = false;
  g_haveShippedMechat = false;
}

int ButtonMap::Id(Action action) const {
  const int i = static_cast<int>(action);
  if (generation_ == kNoGeneration || i < 0 || i >= kActionCount)
    return -1;
  return id_[i];
}

u32 ButtonMap::Mask(Action action) const {
  if (!installed_)
    return 0;
  const int id = Id(action);
  if (id < 0 || id >= kIdEnd)
    return 0;
  const auto *masks = mem::try_at<const ButtonMasks_t>(addr::kButtonMasks);
  return masks ? static_cast<u32>(masks->mask[id]) : 0;
}

void ButtonMap::Install() {
  if (generation_ == kNoGeneration || !TitleLaunched())
    return;
  if (!rowVA_) {
    rowVA_ = gpu::HostHeap::Get().AllocGuest(sizeof(GeneralRow_t), kRowAlign);
    if (!rowVA_) {
      REXBD_WARN_ONCE(g_warnedNoMemory, 0,
                      "input no engine memory for the button map, the shipped "
                      "rows stand");
      return;
    }
  }

  u32 general[kGeneralSlots];
  u32 mechat[kMechatSlots];
  BuildRows(id_, general, mechat);

  if (auto *row = mem::try_at<GeneralRow_t>(rowVA_))
    for (int slot = 0; slot < kGeneralSlots; ++slot)
      row->id[slot] = general[slot];

  if (!g_imageWritable) {
    g_imageWritable =
        MakeWritable(addr::kMechatRows,
                     u32(kMechatRowCount) * u32(sizeof(MechatRow_t))) &&
        MakeWritable(addr::kButtonMasks, sizeof(ButtonMasks_t));
  }
  if (!g_imageWritable) {
    REXBD_ERROR_FIRST(1, "input the mechat map stayed read-only, it keeps the "
                         "shipped buttons");
    return;
  }

  if (!ShippedMechat())
    return;

  for (int row = 0; row < kMechatRowCount; ++row) {
    auto *ids = mem::try_at<MechatRow_t>(
        addr::kMechatRows + u32(row) * u32(sizeof(MechatRow_t)));
    if (!ids)
      continue;
    for (int slot = 0; slot < kMechatSlots; ++slot)
      ids->id[slot] = mechat[slot];
  }

  if (auto *masks = mem::try_at<ButtonMasks_t>(addr::kButtonMasks)) {
    for (int spare = kFirstSpareId; spare < kIdEnd; ++spare) {
      const bool used = Owner(id_, spare, Action::Count) != Action::Count;
      masks->mask[spare] = used ? (1u << spare) : 0u;
    }
  }

  installed_ = true;
}

} // namespace bd::engine

REX_MIDASM_RETURN_IF(bdGetCurrentMapPathSkip, (PPCRegister & result)) {
  const u32 row = bd::engine::ButtonMap::Get().GeneralRowVA();
  if (!row)
    return false;
  result.u32 = row;
  return true;
}
REX_MIDASM_AT(bdGetCurrentMapPathSkip, kbdGetCurrentMapPathSkip, before, r3);
