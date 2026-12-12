#pragma once

#include "engine/input/actions.h"

namespace bd::engine {

using ActionHandler = void (*)();
using ActionAvailable = bool (*)();

class ActionDispatch {
public:
  static ActionDispatch &Get();

  void SetHandler(Action action, ActionHandler handler,
                  ActionAvailable available);

  bool WillDispatch(Action action);

  void Run();

private:
  struct Entry {
    ActionHandler handler;
    ActionAvailable available;
    bool fired;
  };

  void SetDefault(Action action, ActionHandler handler,
                  ActionAvailable available);
  void PrepareDefaults();

  Entry entries_[kActionCount] = {};
};

} // namespace bd::engine
