/**
 * @file  gpu/native_texture_mirror.h
 * @brief   Registry of the host mirrors NativeTexture::Create builds, keyed by
 *          guest VA. The game allocates native textures outside any hooked D3D
 *          create API, so HostResourceHeap has no GuestTexture for them.
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <rex/types.h>

#include "gpu/resources.h"

namespace bd::gpu {

// Resolves a guest VA to its host GuestTexture (HostResourceHeap object or
// native mirror), or nullptr if neither.
GuestTexture *ResolveGuestTexture(u32 guest_va);

// NativeTexture::Evict for every mirror.
void EvictAllNativeTextures();

// Free mirrors evicted while frame slot 'slot' was recording. Drained
// post-fence so the descriptor write + free cannot race an in-flight command
// list.
void DrainEvictedMirrors(u32 slot);

} // namespace bd::gpu
