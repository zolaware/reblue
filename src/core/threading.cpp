/**
 * @file    core/threading.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause - see LICENSE
 */
#include "core/threading.h"

#include "core/logging.h"

#include <rex/platform/thread.h>
#include <rex/types.h>

namespace bd {

void DemoteThreadToBackground() {
  rex::platform::SetCurrentThreadPriority(
      rex::platform::ThreadPriority::kLowest);
}

} // namespace bd
