#pragma once

#include <rex/types.h>

#include "engine/input/actions.h"

namespace bd::engine {

class ButtonMap {
public:
  static ButtonMap &Get();

  static constexpr int kControlTypes = 4;

  void Rebuild();

  int Id(Action action) const;

  static int ShippedId(Action action, int controlType);

  u32 Mask(Action action) const;

  void Install();

  // After the title unloaded. Clears the row address and the installed map.
  void Reset();

  u32 GeneralRowVA() const { return rowVA_; }

private:
  ButtonMap() = default;

  static constexpr u32 kNoGeneration = 0xFFFFFFFFu;

  int id_[kActionCount] = {};
  u32 rowVA_ = 0;
  u32 generation_ = kNoGeneration;
  bool installed_ = false;
};

} // namespace bd::engine
