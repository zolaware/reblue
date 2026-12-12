/**
 * @file    platform/hid.h
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

namespace bd::platform {

// The game draws its own pointer, and mouse look holds it. Look wins.
void SetGameCursorActive(bool active);
void SetLookActive(bool active);

} // namespace bd::platform
