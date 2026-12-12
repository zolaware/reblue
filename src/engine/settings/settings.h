/**
 * @file    engine/settings/settings.h
 * @license BSD 3-Clause, see LICENSE
 */
#pragma once

#include <rex/types.h>

#include "core/settings.h"

namespace bd::engine {

bool IsVibrationEnabled();
bool SetVibration(bool on);

} // namespace bd::engine
