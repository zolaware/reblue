/**
 * @file    engine/graphics/guest_prim.h
 * @brief   The engine's 2D primitive entry points, under one name each.
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 * @license     BSD 3-Clause - see LICENSE
 */
#pragma once

#include <cstddef>

#include <rex/ppc/hook.h>
#include <rex/types.h>

namespace bd::engine {

// Visual::Prim, the 2D primitive state. Only the field read is named.
struct VisualPrim_t {
  u8 _pad00[0x24];
  // Where Visual__SelectRenderTarget leaves the texture it bound.
  be_u32 texture;
};
static_assert(offsetof(VisualPrim_t, texture) == 0x24);

} // namespace bd::engine

// ReXGlue numbers GPR ordinals over integer parameters only, so every register
// a float argument reserves has to be spelled out as a placeholder for the
// ones behind it to sit where the engine reads them.
//
// REX_IMPORT declares a static callable, so every translation unit that
// includes this gets its own and nothing is shared across the link.
REX_IMPORT(__imp__Visual__Prim__ctor, PrimState, u32());
REX_IMPORT(__imp__Visual__SelectRenderTarget, PrimSelectTexture, u32(u32, u32));
REX_IMPORT(__imp__bdPrimBegin, PrimBegin, void(u32, f64));
REX_IMPORT(__imp__bdPrimSetTexture, PrimSetTexture, u32(u32, u32));
REX_IMPORT(__imp__bdPrimPushVertex2D, PrimPushVertex2D,
           u32(f64, f64, f64, f64, u32));
REX_IMPORT(__imp__bdPrimEnd, PrimEnd, u32());
REX_IMPORT(__imp__bdPrimDrawRect2D, PrimDrawRect2D,
           void(f64, f64, f64, f64, f64, u32));
REX_IMPORT(__imp__bdPrimDrawRectRotated, PrimDrawRectRotated,
           u32(f64, f64, f64, f64, f64, f64, u32));
