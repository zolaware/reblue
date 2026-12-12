#pragma once

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <rex/hid/binding.h>
#include <rex/hid/input_system.h>
#include <rex/types.h>

#include "engine/input/actions.h"

namespace bd::engine {

using Source = rex::InputSource;
using SourceKind = rex::InputSourceType;

class Bindings {
public:
  static Bindings &Get();

  void Init(rex::hid::IInputSystem &input);

  // Adds the bind.* cvars to the registry and watches them. The registry keeps
  // the values a config file or the command line carried for them until then,
  // and the set reads them here.
  void Register();
  void Shutdown();

  // Seeds bind.* from the retired hid.keybind_* cvars and the controller type.
  // It reads the shipped button rows out of guest memory, so it runs once the
  // title is up, after Register.
  void Migrate();

  std::vector<Source> Sources(Action action) const;

  // The binds as of the last Reload, read without a lock or a copy. Engine
  // thread only. Everything else calls Sources.
  std::span<const Source> FrameSources(Action action) const;

  // Whether a mouse wheel direction is bound to a Mapped action live under
  // owners. Reads the binds as of the last Reload, engine thread only.
  bool WheelBound(OwnerMask owners) const;

  // Engine thread, once per frame. Copies the binds again when they changed.
  void Reload();

  bool SetSource(Action action, int slot, const Source &source);
  bool SetSources(Action action, std::span<const Source> sources);
  bool Reset(Action action);
  bool ResetContext(ActionContext context);

  std::vector<Action> Conflicts(Action action, const Source &source) const;

  u32 Generation() const { return set_ ? set_->GetGeneration() : 0; }

  void ReportParseErrors();

private:
  Bindings() = default;

  int Slot(Action action) const;

  rex::hid::IInputSystem *input_ = nullptr;
  std::array<rex::hid::BindingConfig, kActionCount> descs_;
  std::array<std::string, kActionCount> descriptions_;
  std::array<int, kActionCount> slot_ = {};
  std::unique_ptr<rex::hid::IBindingSet> set_;
  std::array<std::vector<Source>, kActionCount> frame_;
  u32 frame_generation_ = 0;
  bool migrated_ = false;
};

inline constexpr int kBindGroupCount = 3;
inline constexpr int kBindKeyboard = 0;
inline constexpr int kBindController = 1;
inline constexpr int kBindDeviceCount = 2;
// Two keyboard chips and one controller chip. The controller chip shows an
// action's first pad source, and a rebind or a clear acts on that one,
// leaving a second pad source as it is.
inline constexpr int kBindKeyChips = 2;
inline constexpr int kBindPadChips = 1;
inline constexpr int kBindPadChip = kBindKeyChips;
inline constexpr int kBindChipCount = kBindKeyChips + kBindPadChips;
// Each device's first chip and its chip count, in device order.
inline constexpr int kBindDeviceFirstChip[kBindDeviceCount] = {0, kBindPadChip};
inline constexpr int kBindDeviceChips[kBindDeviceCount] = {kBindKeyChips,
                                                           kBindPadChips};

enum class BindCell : u8 { Blank, Header, Button, AxisKey, Overlay };

// One row of the binding list. The list is every section in jump group
// order, each led by its title. A chip index runs over the keyboard's chips
// and then the controller's.
struct BindEntry {
  BindCell cell = BindCell::Blank;
  engine::ActionContext context{};
  engine::Action action{};
  int direction = -1;
  int overlay = -1;

  bool Bindable() const {
    return cell == BindCell::Button || cell == BindCell::AxisKey ||
           cell == BindCell::Overlay;
  }

  static int Count();
  static BindEntry At(int slot);

  // The entries on the left of the list that jump to a run of sections.
  static int GroupCount();
  static std::string GroupLabel(int group);
  // The group's first section title.
  static int GroupSlot(int group);
  static int GroupOf(int slot);

  static std::string DeviceLabel(int device);
  static constexpr int DeviceOf(int chip) {
    return chip >= kBindPadChip ? kBindController : kBindKeyboard;
  }
  static bool ChipAccepts(int chip, const std::string &token);
  // Every bind of every device, and the overlay binds.
  static bool ResetAll();

  std::string Label() const;
  std::string ChipToken(int chip) const;
  std::string ChipLegend(int chip) const;
  bool ChipFixed(int chip) const;
  bool SetChip(int chip, const std::string &token, std::string *removed) const;
  bool ClearChip(int chip) const;
};

} // namespace bd::engine
