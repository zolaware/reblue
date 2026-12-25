/**
 * @file    gpu/vertex_declaration.h
 * @brief   Guest D3DVERTEXELEMENT9 array -> GuestVertexDeclaration (host input
 *          layout), plus the element hash registry for PSO replay.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <rex/types.h>

namespace bd::gpu {

struct GuestVertexElement;
struct GuestVertexDeclaration;

// The array ends at an element with stream 0xFF.
GuestVertexDeclaration *CreateVertexDeclaration(GuestVertexElement *elements);

GuestVertexDeclaration *FindVertexDeclarationByHash(u64 hash);

void ResetVertexDeclarations();

} // namespace bd::gpu
