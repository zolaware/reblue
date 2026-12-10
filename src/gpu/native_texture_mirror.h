/**
 * @file  gpu/native_texture_mirror.h
 * @brief   Registry and builder for BD native (bdAllocRenderBuffer) content
 *          textures, keyed by guest VA. Native textures are engine-allocated
 *          outside any hooked D3D create API, so HostResourceHeap has no
 *          GuestTexture for them. The bdAllocRenderBuffer hook decodes the
 *          Xenos fetch constant, untiles the DXT data and registers a host BC
 *          mirror here. LoadTexture__Release evicts on free.
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <rex/types.h>

#include "gpu/resources.h"

namespace bd::gpu {

// nullptr when format/dimension unsupported or the build fails. name_va is the
// guest VA of the asset basename (bdAllocRenderBuffer arg0), logged on
// rejection to identify which content textures reblue cannot mirror, or 0 if
// unknown. Call only at guest texture creation: a cached entry at the same VA
// is treated as stale (prior occupant freed via an unhooked path) and rebuilt.
GuestTexture *GetOrCreateNativeMirror(u32 guest_va, u32 name_va = 0);

// Resolves a guest VA to its host GuestTexture (HostResourceHeap object or
// native mirror), or nullptr if neither.
GuestTexture *ResolveGuestTexture(u32 guest_va);

// Queues the host GuestTexture for deferred teardown.
void EvictNativeTexture(u32 guest_va);

// EvictNativeTexture for every mirror.
void EvictAllNativeTextures();

// Free mirrors evicted while frame slot 'slot' was recording. Drained
// post-fence so the descriptor write + free cannot race an in-flight command
// list.
void DrainEvictedNativeTextures(u32 slot);

} // namespace bd::gpu
