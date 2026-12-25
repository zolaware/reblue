/**
 * @file    engine/graphics/scene_graph.cpp
 * @brief   Registers the geometry block of each scene graph with the renderer
 *          while the scene graph lives.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include <cstddef>

#include <rex/ppc/midasm.h>
#include <rex/types.h>

#include "gpu/gpu.h"

namespace bd::engine {

namespace {

struct BDSceneGraphObject_t {
  u8 _pad00[0x04];
  be_u32 hdbHeader1;
  u8 _pad08[0x18 - 0x08];
  // XPhysicalAllocEx geometry block base, 0 = model has no geometry block.
  be_u32 physicalBlockBase;

  // HDB header[1] copy taken at build. The exact size passed to
  // XPhysicalAllocEx.
  u32 BlockSize() const { return (u32(hdbHeader1) >> 1) & 0x0FFF0000u; }
};
static_assert(offsetof(BDSceneGraphObject_t, hdbHeader1) == 0x04);
static_assert(offsetof(BDSceneGraphObject_t, physicalBlockBase) == 0x18);

} // namespace

} // namespace bd::engine

// Before bdSceneGraphDestroy's XPhysicalFree.
REX_MIDASM_HOOK(bdSceneGraphDestroyHook,
                (u32 block_base, const bd::engine::BDSceneGraphObject_t *obj)) {
  if (!block_base)
    return;
  if (!obj)
    return;
  bd::gpu::PhysicalBuffers::Get().RemoveBlock(block_base, obj->BlockSize());
}
REX_MIDASM_AT(bdSceneGraphDestroyHook, kbdSceneGraphDestroyHook, before, r3,
              r31);

// After obj+0x18 receives the block base and before the meshes are
// bump-allocated into it.
REX_MIDASM_HOOK(bdSceneGraphBuildHook,
                (const bd::engine::BDSceneGraphObject_t *obj)) {
  if (!obj)
    return;
  const u32 block_base = obj->physicalBlockBase;
  if (!block_base)
    return;
  const u32 block_size = obj->BlockSize();
  if (!block_size)
    return;
  bd::gpu::PhysicalBuffers::Get().AddBlock(block_base, block_size);
}
REX_MIDASM_AT(bdSceneGraphBuildHook, kbdSceneGraphBuildHook, before, r31);
