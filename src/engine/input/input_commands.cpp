#include <string>
#include <string_view>

#include <rex/string/text.h>
#include <rex/module.h>
#include <rex/hid/input_system.h>

#include "core/cvar_table.h"

#include "core/logging.h"
#include "engine/input/action_state.h"
#include "engine/input/binding_registry.h"
#include "engine/input/button_map.h"
#include "engine/input/input_sources.h"
#include "platform/platform.h"

rex::Result<void> bd::commands::InputBinds(std::string_view) {
  auto &b = bd::engine::Bindings::Get();
  for (int i = 0; i < bd::engine::kActionCount; ++i) {
    const auto action = static_cast<bd::engine::Action>(i);
    std::string list;
    for (const auto &s : b.Sources(action)) {
      const std::string formatted =
          REX_INTERFACE(rex::hid::IInputSystem)->InputSourceToString(s);
      if (formatted.empty())
        continue;
      if (!list.empty())
        list += ", ";
      list += formatted;
    }
    REXBD_INFO("input {} = {}", bd::engine::ToString(action),
            list.empty() ? "unbound" : list);
  }
  return rex::Ok();
}


rex::Result<void> bd::commands::InputResetBinds(std::string_view args) {
  const std::string_view name = rex::string::Trim(args, " \t");

  bool changed = false;
  if (name.empty()) {
    changed = bd::engine::BindEntry::ResetAll();
  } else {
    int found = -1;
    for (int i = 0; i < bd::engine::kActionCount; ++i) {
      if (name == bd::engine::ToString(static_cast<bd::engine::Action>(i)))
        found = i;
    }
    if (found < 0) {
      REXBD_ERROR("input no action named '{}'", name);
      return rex::Ok();
    }
    changed = bd::engine::Bindings::Get().Reset(
        static_cast<bd::engine::Action>(found));
  }

  const std::string_view what = name.empty() ? "every bind" : name;
  if (!changed) {
    REXBD_INFO("input {} already at its default", what);
    return rex::Ok();
  }
  bd::cvars::Get().Flush();
  REXBD_INFO("input {} reset to its default", what);
  return rex::Ok();
}

rex::Result<void> bd::commands::InputSourcesDump(std::string_view) {
  const auto &s = bd::engine::InputSources::Get();
  REXBD_INFO("input pad held=0x{:08X} analog={:.2f},{:.2f},{:.2f},{:.2f}",
          s.PadHeld(), s.PadAnalog(0), s.PadAnalog(1), s.PadAnalog(2),
          s.PadAnalog(3));
  return rex::Ok();
}


rex::Result<void> bd::commands::InputActionsDump(std::string_view) {
  const auto &a = bd::engine::InputActions::Get();
  for (int i = 0; i < bd::engine::kActionCount; ++i) {
    const auto action = static_cast<bd::engine::Action>(i);
    REXBD_INFO("input {} held={} pressed={} repeat={}",
            bd::engine::ToString(action), a.Held(action),
            a.Pressed(action), a.Repeat(action));
  }
  REXBD_INFO("input left={:.2f},{:.2f} right={:.2f},{:.2f}",
          a.Axis(bd::engine::AxisPair::Left, 0),
          a.Axis(bd::engine::AxisPair::Left, 1),
          a.Axis(bd::engine::AxisPair::Right, 0),
          a.Axis(bd::engine::AxisPair::Right, 1));
  return rex::Ok();
}


rex::Result<void> bd::commands::InputMap(std::string_view) {
  auto &m = bd::engine::ButtonMap::Get();
  m.Rebuild();
  for (int i = 0; i < bd::engine::kActionCount; ++i) {
    const auto action = static_cast<bd::engine::Action>(i);
    if (bd::engine::Describe(action).kind !=
        bd::engine::ActionKind::Mapped)
      continue;
    REXBD_INFO("input {} -> id {} mask 0x{:08X}",
            bd::engine::ToString(action), m.Id(action), m.Mask(action));
  }
  return rex::Ok();
}

