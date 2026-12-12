/**
 * @file    gpu/settings.h
 * @brief   Graphics settings.
 * @license BSD 3-Clause, see LICENSE
 */
#pragma once

#include <rex/types.h>

#include "core/settings.h"

namespace bd::gpu {

bool IsVsyncEnabled();
bool SetVsync(bool on);

i32 GetFPSLimit();
bool SetFPSLimit(i32 limit);

} // namespace bd::gpu
