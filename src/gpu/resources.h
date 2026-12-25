/**
 * @file    gpu/resources.h
 * @brief   The records the renderer keeps for each guest D3D9 resource:
 *          textures, buffers, shaders, vertex declarations.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 *
 * Each struct opens with the X360 header layout the recompiled engine reads
 * (see gpu/d3d.h) and continues with the NRI objects backing it.
 */
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <cmath>
#include <cstddef>
#include <memory>
#include <rex/types.h>
#include <rex/utility.h>
#include <rex/xenos/format.h>
#include <span>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "gpu/command_list.h"
#include "gpu/d3d.h"
#include "gpu/nri_interface.h"
#include "gpu/shaders/shader_cache.h"

namespace bd::gpu {

struct VideoState;

enum class ResourceType : u32 {
  Texture = 0,
  VolumeTexture = 1,
  VertexBuffer = 2,
  IndexBuffer = 3,
  RenderTarget = 4,
  DepthStencil = 5,
  VertexDeclaration = 6,
  VertexShader = 7,
  PixelShader = 8,
  SurfaceLevel = 9,
};

constexpr bool IsTexture(ResourceType type) {
  return type == ResourceType::Texture ||
         type == ResourceType::VolumeTexture ||
         type == ResourceType::RenderTarget ||
         type == ResourceType::DepthStencil;
}

struct ResourceEntry {
  u32 guest_va = 0;
  ResourceType type = ResourceType::Texture;
};

union GuestTextureX360 {
  D3DTexture as_texture;
  D3DSurface as_surface;
};
REX_STATIC_ASSERT_SIZE(GuestTextureX360, 0x34);

// What a shader sees the texture as, which selects its bindless array.
enum class TextureDimension : u8 {
  kUnknown,
  k2D,
  k3D,
  kCube,
};

// The D3D12 texture data pitch alignment.
constexpr u32 kUploadRowAlignment = 256;

// row_pitch is a multiple of kUploadRowAlignment.
struct TextureLevel {
  const void *data = nullptr;
  size_t size = 0;
  u32 row_pitch = 0;
  u32 mip = 0;
  u32 layer = 0;
};

struct UploadedTextureDesc {
  TextureDimension dimension = TextureDimension::k2D;
  rex::xenos::TextureFormat format = rex::xenos::TextureFormat::k_8_8_8_8;
  u32 width = 0;
  u32 height = 0;
  u32 depth = 0;
  u32 mip_levels = 1;
};

struct GuestTexture : rex::NonCopyable {
  GuestTextureX360 x360;

  ResourceType type = ResourceType::Texture;

  // Written only through SetTexture.
  NRIPtr<nri::Texture> textureHolder;
  nri::Texture *texture = nullptr;
  NRIPtr<nri::Descriptor> textureView;
  // The render or depth target view, created by Target on first use.
  NRIPtr<nri::Descriptor> attachmentView;
  // width and height are what the engine asked for and what it reads back
  // through the GetDesc calls. The host resource is hostWidth by hostHeight,
  // the logical size times the per-axis scale.
  u32 width = 0;
  u32 height = 0;
  // Written only through SetScale.
  float scaleX = 1.0f;
  float scaleY = 1.0f;
  u32 hostWidth = 0;
  u32 hostHeight = 0;
  u32 depth = 0;
  u32 mipLevels = 1;
  nri::Format format = nri::Format::UNKNOWN;
  u32 guestFormat = 0;
  // Written only through SetDescriptorIndex.
  u32 descriptorIndex = ~u32{0};
  // Written by the CommandList that transitions the texture.
  nri::AccessLayoutStage state = kStateUndefined;
  // Set when the surface is created or reissued, until something writes or
  // reads it. The host resource of a reissued surface keeps its state.
  bool fresh = true;
  // Written only through SetViewDimension.
  TextureDimension viewDimension = TextureDimension::kUnknown;
  // Written only through SetSampleCount.
  nri::Sample_t sampleCount = 1;
  // Written only through SetSourceSurface.
  GuestTexture *sourceSurface = nullptr;
  std::unordered_set<GuestTexture *> destinationTextures;
  float resolveExpScale = 1.0f;
  u32 resolveLevel = 0;
  u32 resolveFace = 0;
  bool registered = false;
  bool pendingDestroy = false;
  bool reflection = false;
  // Set by the shadow creation sites, which have a size setting of their own.
  bool scaleExempt = false;
  // The SurfaceRegistry pool a surface was created in, 0 for the shared one.
  u8 surfacePool = 0;
  // Any CPU write marks content that a recreate at another size would lose.
  bool cpuWritten = false;
  // The first GPU write decides once whether this texture takes the host scale.
  bool scaleDecided = false;
  bool roleNamed = false;
  u32 mappedMemory = 0;
  // Written only through SetCompanion2D and SetCompanionCube.
  std::unique_ptr<GuestTexture> companion2D;
  std::unique_ptr<GuestTexture> companionCube;

  static u32 HostExtent(u32 logical, float scale) {
    return logical ? std::max(1u, static_cast<u32>(std::lround(
                                      static_cast<float>(logical) * scale)))
                   : 0u;
  }
  void SetSize(u32 w, u32 h) {
    width = w;
    height = h;
    hostWidth = HostExtent(w, scaleX);
    hostHeight = HostExtent(h, scaleY);
  }

  // The binding a pass renders to this texture through, empty when the view
  // cannot be created. Valid while the texture keeps its host resource.
  Attachment Target();

  // A texture that holds the levels, readable by shaders. nullptr on failure.
  static std::unique_ptr<GuestTexture>
  CreateMirror(const UploadedTextureDesc &desc,
               std::span<const TextureLevel> levels);
  // Records into the open command list.
  static std::unique_ptr<GuestTexture>
  CreateUploadedLocked(VideoState &s, const UploadedTextureDesc &desc,
                       std::span<const TextureLevel> levels, const char *tag);

  // A sampled color target that a host pass writes and a later one reads.
  // nullptr on failure.
  static std::unique_ptr<GuestTexture>
  CreateScratchLocked(u32 width, u32 height, nri::Format format,
                      std::string_view tag);
  static void RetireLocked(std::unique_ptr<GuestTexture> &t);

  nri::TextureDesc HostDesc() const;

  // Recreates the host resource at the current logical size and scale. Contents
  // are dropped.
  void Recreate();
  void Resize(u32 w, u32 h);

  // Hands the host objects to the current frame slot, which frees them after
  // its fence.
  void ParkGPUObjects();
  void ParkGPUObjectsLocked();

  // Before the engine's first GPU write: gives the texture the host scale once
  // if it is a plain render-capable 2D texture nothing has written yet.
  void PromoteForGPUWrite();
  // Puts a host scaled texture back to scale 1 before its first CPU write.
  void DemoteForCPUWrite();
  // Call before a promoted texture is freed.
  void ForgetPromoted();

  // Row pitch in bytes of mappedMemory, 0 for an unknown format.
  u32 LockPitch() const;
  // Copies mappedMemory into subresource 0 through the upload ring.
  void UploadMapped();

  // Steps on every change to any texture's host resource, state, resolve
  // link, descriptor, view dimension, sample count, scale or companions, on
  // every texture destroyed and on every texture slot bind. The draw path
  // skips its sampled texture transitions while the value is unchanged.
  static u64 StateGeneration() {
    return stateGeneration.load(std::memory_order_relaxed);
  }
  static void MarkStateChanged() {
    stateGeneration.fetch_add(1, std::memory_order_relaxed);
  }
  // Steps with StateGeneration on every change except a state change and a
  // slot bind. The shared constants reuse their per-slot results while the
  // value is unchanged.
  static u64 SampleGeneration() {
    return sampleGeneration.load(std::memory_order_relaxed);
  }
  static void MarkSampleChanged() {
    sampleGeneration.fetch_add(1, std::memory_order_relaxed);
    MarkStateChanged();
  }
  // False for a null texture. The caller parked the objects of the old one.
  bool SetTexture(NRIPtr<nri::Texture> host) {
    textureHolder = std::move(host);
    texture = textureHolder.get();
    state = kStateUndefined;
    fresh = true;
    roleNamed = false;
    MarkSampleChanged();
    return texture != nullptr;
  }
  void SetSourceSurface(GuestTexture *src) {
    sourceSurface = src;
    MarkSampleChanged();
  }
  void SetDescriptorIndex(u32 index) {
    descriptorIndex = index;
    MarkSampleChanged();
  }
  void SetViewDimension(TextureDimension d) {
    viewDimension = d;
    MarkSampleChanged();
  }
  void SetSampleCount(nri::Sample_t c) {
    sampleCount = c;
    MarkSampleChanged();
  }
  // Leaves hostWidth and hostHeight as they are. Callers follow with SetSize
  // or Recreate.
  void SetScale(float x, float y) {
    scaleX = x;
    scaleY = y;
    MarkSampleChanged();
  }
  void SetCompanion2D(std::unique_ptr<GuestTexture> t) {
    companion2D = std::move(t);
    MarkSampleChanged();
  }
  void SetCompanionCube(std::unique_ptr<GuestTexture> t) {
    companionCube = std::move(t);
    MarkSampleChanged();
  }

  GuestTexture *Content() {
    return sourceSurface && sourceSurface->texture ? sourceSurface : this;
  }
  bool CanCopyFrom(const GuestTexture &source) const {
    return source.hostWidth == hostWidth && source.hostHeight == hostHeight &&
           source.format == format && source.sampleCount == 1 &&
           resolveExpScale == 1.0f;
  }

  GuestTexture() = default;
  explicit GuestTexture(ResourceType t) : type(t) {}
  ~GuestTexture() { MarkSampleChanged(); }

private:
  static inline std::atomic<u64> stateGeneration{0};
  static inline std::atomic<u64> sampleGeneration{0};
};

struct GuestBuffer : rex::NonCopyable {
  D3DVertexBuffer x360; // == D3DIndexBuffer layout

  ResourceType type = ResourceType::VertexBuffer;

  NRIPtr<nri::Buffer> buffer;
  // Block mode: a physical mesh can be a non-owning offset view into a shared
  // per-block host buffer (owned by physical_buffers' block map). Then
  // draw/lock bind blockBuffer at blockOffset, 'buffer' stays null, and the
  // block owns the lifetime. Host buffers leave blockBuffer null and own
  // 'buffer'.
  nri::Buffer *blockBuffer = nullptr;
  u32 blockOffset = 0;
  // Guest memory scratch the engine Locks into. Host VB/IB: a reblue
  // System heap block owned here (ownsMirror), freed on destroy. Physical
  // buffers: aliases the engine's own base address (!ownsMirror).
  u32 guestMirrorVa = 0;
  bool ownsMirror = false;
  u32 dataSize = 0;
  // Index buffers only.
  nri::IndexType indexType = nri::IndexType::UINT16;

  // True once a host buffer (owned or block-shared) backs this buffer.
  bool hasBuffer() const { return blockBuffer != nullptr || buffer != nullptr; }
  // 'offset' bytes in, past the block view's base. Caller checks hasBuffer().
  BufferRef bufferRef(u32 offset) const {
    return {blockBuffer ? blockBuffer : buffer.get(), blockOffset + offset};
  }

  GuestBuffer() = default;
  explicit GuestBuffer(ResourceType t) : type(t) {}
};

// VertexShader / PixelShader, both bare D3DResource (24 bytes).
struct GuestShader : rex::NonCopyable {
  D3DVertexShader x360; // == D3DPixelShader layout

  ResourceType type = ResourceType::VertexShader;

  // Index 1 is a pixel shader that discards on the alpha test.
  // A null bytecode means not built.
  nri::ShaderDesc shaders[2]{};
  // Backs shaders[i].bytecode when the cache does not hold it decoded.
  std::vector<u8> bytecode[2];
  const ShaderCacheEntry *shaderCacheEntry = nullptr;
  // The constant table declares ReflectTexture, the plane reflection.
  bool samplesReflection = false;

  GuestShader() = default;
  explicit GuestShader(ResourceType t) : type(t) {}
};

u64 ShaderHash(const GuestShader *s);

struct GuestVertexElement {
  be_u16 stream;
  be_u16 offset;
  be_u32 type;
  u8 method;
  u8 usage;
  u8 usageIndex;
  u8 padding;
};
REX_STATIC_ASSERT_SIZE(GuestVertexElement, 0x0C);

enum class D3DDeclUsage : u8;

struct GuestVertexDeclaration : rex::NonCopyable {
  D3DVertexDeclaration x360;

  ResourceType type = ResourceType::VertexDeclaration;

  u64 hash = 0;
  std::vector<nri::VertexAttributeDesc> attributes;
  std::bitset<256> usages;
  // The D3DDECLTYPE of each vertex shader input, by location. 0 where the
  // declaration omits the input.
  std::array<u32, 12> vertexInputTypes{};

  bool Declares(D3DDeclUsage usage) const {
    return usages[static_cast<u8>(usage)];
  }

  GuestVertexDeclaration() = default;
};

// What D3DTexture_GetSurfaceLevel returns. SurfaceInfo holds the parent texture
// VA.
struct GuestSurfaceLevel {
  D3DSurface x360;

  ResourceType type = ResourceType::SurfaceLevel;
};

// Reserved bindless descriptors for unbound textures: a shader may legally
// index these for dimensions it does not use.
enum : u32 {
  kNullTexture2DDescriptorIndex = 0,
  kNullTexture3DDescriptorIndex = 1,
  kNullTextureCubeDescriptorIndex = 2,
  kNullTextureDescriptorCount = 3,
};

// Sentinel for "not registered with the bindless heap yet".
constexpr u32 kInvalidDescriptorIndex = ~u32{0};

GuestShader *CreateShader(const be_u32 *function, ResourceType type);

// alphaTest selects the version of a pixel shader that discards on the alpha
// test, and a vertex shader ignores it. nullptr on failure.
const nri::ShaderDesc *GetOrCreateShader(GuestShader *shader, bool alphaTest);

// By microcode hash (== ShaderCacheEntry::hash). nullptr if not yet created.
GuestShader *FindGuestShaderByHash(u64 hash);

// Unlinks every cache entry from the shader a title load created for it.
void ResetShaderCacheEntries();

// 4x4 neutral-white, process lifetime. SetTexture substitutes it for content
// textures reblue cannot resolve.
GuestTexture *GetOrCreateDebugTexture();

} // namespace bd::gpu
