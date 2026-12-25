/**
 * @file    gpu/vertex_declaration.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/vertex_declaration.h"

#include <algorithm>
#include <mutex>
#include <span>
#include <tuple>
#include <unordered_map>
#include <vector>

#include <rex/hash.h>

#include "core/logging.h"
#include "generated/shaders/shared_constants.h"
#include "gpu/device.h"
#include "gpu/format.h"
#include "gpu/host_heap.h"
#include "gpu/pipeline/pipeline_precache.h"

namespace bd::gpu {

namespace {
std::mutex g_declByHashMutex;
std::unordered_map<u64, GuestVertexDeclaration *> g_declByHash;
struct Location {
  D3DDeclUsage usage;
  u32 usageIndex;
  u32 location;
};
constexpr Location kLocations[] = {
    {D3DDeclUsage::kPosition, 0, rex::shader::kPosition0Location},
    {D3DDeclUsage::kPosition, 1, rex::shader::kPosition1Location},
    {D3DDeclUsage::kPosition, 2, rex::shader::kPosition2Location},
    {D3DDeclUsage::kPosition, 3, rex::shader::kPosition3Location},
    {D3DDeclUsage::kPosition, 4, rex::shader::kPosition4Location},
    {D3DDeclUsage::kNormal, 0, rex::shader::kNormal0Location},
    {D3DDeclUsage::kTangent, 0, rex::shader::kTangent0Location},
    {D3DDeclUsage::kTexCoord, 0, rex::shader::kTexCoord0Location},
    {D3DDeclUsage::kTexCoord, 1, rex::shader::kTexCoord1Location},
    {D3DDeclUsage::kTexCoord, 2, rex::shader::kTexCoord2Location},
    {D3DDeclUsage::kColor, 0, rex::shader::kColor0Location},
};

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

// The [[vk::location]] values in bd_2d_blit_vs.hlsl.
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

  // BD passes some declarations from read-only memory, so the elements are
  // never written.
  std::vector<GuestVertexElement> normalized(elements,
                                             elements + element_count);
  for (auto &e : normalized)
    e.padding = 0;

  const u64 hash = rex::HashXXH3(
      std::span<const u8>(reinterpret_cast<const u8 *>(normalized.data()),
                          normalized.size() * sizeof(GuestVertexElement)));

  auto *decl = HostResourceHeap::Alloc<GuestVertexDeclaration>();
  if (!decl) {
    REXBD_ERROR("CreateVertexDeclaration: HostResourceHeap::Alloc failed "
             "(elements={}, hash=0x{:X}), returning null decl",
             element_count, hash);
    return nullptr;
  }
  decl->hash = hash;

  for (const auto &e : normalized) {
    decl->usages.set(e.usage);
    const D3DDeclType type = decl_type_of(e);
    const auto usage = static_cast<D3DDeclUsage>(e.usage);
    const u32 usage_index = e.usageIndex;
    const u32 location = resolve_location(usage, usage_index);
    if (location == kNoLocation)
      continue;

    const nri::Format format = ConvertDeclType(type);
    if (format == nri::Format::UNKNOWN) {
      REXBD_ERROR("CreateVertexDeclaration: unsupported type 0x{:X} for {}{} "
                  "(hash=0x{:X})",
                  u32(type), ConvertDeclUsage(usage), usage_index, hash);
      continue;
    }

    decl->vertexInputTypes[location] = u32(type);
    decl->attributes.push_back(
        {.d3d = {.semanticName = ConvertDeclUsage(usage),
                 .semanticIndex = usage_index},
         .vk = {.location = location},
         .offset = e.offset,
         .format = format,
         .streamIndex = e.stream});
  }

  // D3D12 and Vulkan both need an element for every input a shader declares.
  for (const auto &loc : kLocations) {
    if (decl->vertexInputTypes[loc.location] == 0) {
      decl->attributes.push_back(
          {.d3d = {.semanticName = ConvertDeclUsage(loc.usage),
                   .semanticIndex = loc.usageIndex},
           .vk = {.location = loc.location},
           .format = nri::Format::R32_UINT,
           .streamIndex = 15});
    }
  }

  {
    std::lock_guard<std::mutex> lock(g_declByHashMutex);
    g_declByHash.try_emplace(hash, decl);
  }

  PipelinePrecache::Get().DrainPending();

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
