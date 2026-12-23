/**
 * @file    engine/d2anime/cursor_task.h
 * @brief   The bobbing arrows the engine's menus draw.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause - see LICENSE
 */
#pragma once

#include <rex/types.h>

namespace bd::engine {

// Names the list or menu whose arrows are being drawn. Within it an arrow drawn
// with a nonzero tick counter bobs between the ticks.
class ArrowScope {
public:
  explicit ArrowScope(u32 owner);
  ~ArrowScope();
  ArrowScope(const ArrowScope &) = delete;
  ArrowScope &operator=(const ArrowScope &) = delete;

private:
  u32 outer_;
};

} // namespace bd::engine
