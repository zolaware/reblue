/**
 * @file    gpu/vertex_declaration.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/vertex_declaration.h"

#include <algorithm>
#include <memory>
#include <mutex>
#include <tuple>
#include <unordered_map>
#include <vector>

#include <rex/hash.h>

#include "core/logging.h"
#include "gpu/device.h"
#include "gpu/format.h"
#include "gpu/host_resource_heap.h"
#include "gpu/pipeline/pso_recorder.h"

#define SHADER_COMMON_HOST
#include <shader_common.h>

namespace bd::gpu {

namespace {
// Element hash -> live GuestVertexDeclaration, so the PSO recorder/replay can
// resolve a serialized decl hash back to its host object. Written by
// CreateVertexDeclaration, read by FindVertexDeclarationByHash on the
// background replay thread, hence its own mutex.
std::mutex g_declByHashMutex;
std::unordered_map<u64, GuestVertexDeclaration *> g_declByHash;
// The table the recompiler tags [[vk::location]] from.
struct Location {
  D3DDeclUsage usage;
  u32 usageIndex;
  u32 location;
};
#define REBLUE_VERTEX_LOCATION_ROW(u, i, l) {D3DDeclUsage::k##u, i, l},
constexpr Location kLocations[] = {
    REBLUE_VERTEX_INPUT_LOCATIONS(REBLUE_VERTEX_LOCATION_ROW)};
#undef REBLUE_VERTEX_LOCATION_ROW

static_assert(std::ranges::all_of(kLocations, [](const Location &loc) {
  return loc.location <
         std::tuple_size_v<decltype(GuestVertexDeclaration::vertexInputTypes)>;
}));

constexpr u32 kNoLocation = ~u32{0};

constexpr auto resolve_location = [](D3DDeclUsage usage, u32 usage_index) {
  for (const auto &loc : kLocations) {
    if (loc.usage == usage && loc.usageIndex == usage_index) {
      return loc.location;
    }
  }
  return kNoLocation;
};

// bd_2d_blit_vs.hlsl writes these three [[vk::location]] values by hand.
static_assert(resolve_location(D3DDeclUsage::kPosition, 0) == 0 &&
              resolve_location(D3DDeclUsage::kTexCoord, 0) == 7 &&
              resolve_location(D3DDeclUsage::kColor, 0) == 10);
} // namespace

GuestVertexDeclaration *CreateVertexDeclaration(GuestVertexElement *elements) {
  auto decl_type_of = [](const GuestVertexElement &e) {
    return static_cast<D3DDeclType>(u32(e.type));
  };

  auto is_end = [&](const GuestVertexElement &e) {
    return e.stream == 0xFF || decl_type_of(e) == D3DDeclType::kUnused;
  };

  u32 element_count = 0;
  for (auto *e = elements; !is_end(*e); ++e) {
    ++element_count;
  }

  // The guest D3DDevice_CreateVertexDeclaration treats the caller's
  // element array as const, only reading ->Stream and memcpy'ing it, and BD
  // passes some decls from read-only .rdata (the CRI/Sofdec movie quad decl at
  // word_82069D80), so normalizing padding in place AVs. Zero the padding in a
  // local copy and hash that for a stable cache key.
  std::vector<GuestVertexElement> normalized(elements,
                                             elements + element_count + 1);
  for (auto &ne : normalized)
    ne.padding = 0;

  const u64 hash = rex::HashXXH3(std::span<const u8>(
      reinterpret_cast<const u8 *>(normalized.data()),
      element_count * sizeof(GuestVertexElement)));

  auto *decl = HostResourceHeap::Alloc<GuestVertexDeclaration>();
  if (!decl) {
    REXBD_ERROR("CreateVertexDeclaration: HostResourceHeap::Alloc failed "
             "(elements={}, hash=0x{:X}), returning null decl",
             element_count, hash);
    return nullptr;
  }
  decl->hash = hash;

  std::vector<plume::RenderInputElement> input_elements;
  for (auto *e = elements; !is_end(*e); ++e) {
    const D3DDeclType type = decl_type_of(*e);
    const auto usage = static_cast<D3DDeclUsage>(e->usage);
    const u32 usage_index = e->usageIndex;
    // Off the table means no shader declares it.
    const u32 location = resolve_location(usage, usage_index);
    if (location == kNoLocation)
      continue;

    const plume::RenderFormat format = ConvertDeclType(type);
    if (format == plume::RenderFormat::UNKNOWN) {
      REXBD_ERROR("CreateVertexDeclaration: unsupported type 0x{:X} for {}{} "
                  "(hash=0x{:X})",
                  u32(type), ConvertDeclUsage(usage), usage_index, hash);
      continue;
    }

    decl->vertexInputTypes[location] = u32(type);
    input_elements.push_back(
        plume::RenderInputElement(ConvertDeclUsage(usage), usage_index,
                                  location, format, e->stream, e->offset));
  }

  // Every input the shaders can declare needs an element: D3D12 wants one per
  // declared VS input (STATE_CREATION MISSINGELEMENT #65) and Vulkan wants an
  // attribute at every declared location. The omitted ones read slot 15, and
  // decodeVertexInput ignores the value.
  for (const auto &loc : kLocations) {
    if (decl->vertexInputTypes[loc.location] == 0) {
      input_elements.push_back(plume::RenderInputElement(
          ConvertDeclUsage(loc.usage), loc.usageIndex, loc.location,
          plume::RenderFormat::R32_UINT, 15, 0));
    }
  }

  decl->inputElements =
      std::make_unique<plume::RenderInputElement[]>(input_elements.size());
  std::copy(input_elements.begin(), input_elements.end(),
            decl->inputElements.get());
  decl->inputElementCount = static_cast<u32>(input_elements.size());

  decl->vertexElements =
      std::make_unique<GuestVertexElement[]>(element_count + 1);
  std::copy(normalized.begin(), normalized.end(), decl->vertexElements.get());
  decl->vertexElementCount = element_count + 1;

  {
    std::lock_guard<std::mutex> lock(g_declByHashMutex);
    // First creation wins: identical element arrays hash equal and build an
    // equivalent declaration, so a later duplicate need not overwrite.
    g_declByHash.try_emplace(hash, decl);
  }

  // Let boot cache replay enqueue any pending PSO waiting on this decl hash.
  DrainReplayPending();

  return decl;
}

GuestVertexDeclaration *FindVertexDeclarationByHash(u64 hash) {
  std::lock_guard<std::mutex> lock(g_declByHashMutex);
  auto it = g_declByHash.find(hash);
  return it != g_declByHash.end() ? it->second : nullptr;
}

void ResetVertexDeclarations() {
  std::lock_guard<std::mutex> lock(g_declByHashMutex);
  g_declByHash.clear();
}

} // namespace bd::gpu
