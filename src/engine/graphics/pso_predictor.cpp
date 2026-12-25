/**
 * @file    engine/graphics/pso_predictor.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/graphics/pso_predictor.h"

#include <algorithm>
#include <cstddef>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <rex/hash.h>
#include <rex/ppc/midasm.h>
#include <rex/types.h>
#include <rex/utility.h>

#include "core/cvar_table.h"
#include "core/logging.h"
#include "core/mem.h"
#include "engine/graphics/visual_object.h"
#include "gpu/gpu.h"

namespace bd::engine {

namespace addr {
inline constexpr u32 kShaderTable = 0x82DDBA90;
} // namespace addr

namespace {

using gpu::PipelineState;
#include "engine/graphics/cache/pso_state_templates.h"

constexpr u32 kTechniqueCount = 32;
constexpr u32 kColumnCount = 6;
constexpr u32 kSkinCount = 2;
constexpr u32 kToonMarkerValue = 12;

// Entry of the table bdShaderSystemCreateShaderTable builds, by technique, then
// column, then skin. The handles are hcg slots holding the D3D shader VA.
struct ShaderTableEntry_t {
  /* 0x00 */ char vsPath[0x40];
  /* 0x40 */ be_u32 vsHandle;
  /* 0x44 */ char psPath[0x40];
  /* 0x84 */ be_u32 psHandle;
};
REX_STATIC_ASSERT_SIZE(ShaderTableEntry_t, 0x88);
static_assert(offsetof(ShaderTableEntry_t, vsHandle) == 0x40);
static_assert(offsetof(ShaderTableEntry_t, psPath) == 0x44);
static_assert(offsetof(ShaderTableEntry_t, psHandle) == 0x84);

// Slot of the 32-entry declaration cache at 0x82DBE830, which
// hcgVertexDeclarationRegist keys by packed vertex format word and whose
// address it returns. position4Count counts the 16-byte POSITION streams the
// format carries, and no guest code reads it back.
struct VertexDeclSlot_t {
  /* 0x00 */ u8 stride;
  /* 0x01 */ u8 _pad01[0x01];
  /* 0x02 */ u8 position4Count;
  /* 0x03 */ u8 _pad03[0x01];
  /* 0x04 */ be_u16 refCount;
  /* 0x06 */ u8 _pad06[0x02];
  /* 0x08 */ be_u32 formatWord;
  /* 0x0C */ be_u32 decl;
};
REX_STATIC_ASSERT_SIZE(VertexDeclSlot_t, 0x10);
static_assert(offsetof(VertexDeclSlot_t, refCount) == 0x04);
static_assert(offsetof(VertexDeclSlot_t, formatWord) == 0x08);
static_assert(offsetof(VertexDeclSlot_t, decl) == 0x0C);

struct TableSlot {
  gpu::GuestShader *vs = nullptr;
  gpu::GuestShader *ps = nullptr;
};

struct DeclRecord {
  gpu::GuestVertexDeclaration *decl;
  u8 stride;
  bool skinned;
};

// LoadModel assets are shared by name (bdLoadModelFindOrCreate refcounts).
// Decls belong to the asset, techniques to the requesting VisualObjects.
struct AssetInfo {
  std::vector<DeclRecord> decls;
  std::vector<u32> requesters; // VisualObject VAs
};

rex::ScopeGuard g_msaaWatch;

std::mutex g_mutex;
TableSlot g_slots[kTechniqueCount][kColumnCount][kSkinCount];
bool g_tableSnapshotted = false;
std::unordered_map<u32, AssetInfo> g_assets;             // by LoadModel VA
std::unordered_map<u32, std::vector<u32>> g_modelTechs;  // by VO VA
std::unordered_map<u32, std::vector<u32>> g_modelAssets; // VO -> LMs
std::unordered_set<u64> g_emitted; // (tech, declHash) emission guard
thread_local u32 t_currentAssetVa = 0;
thread_local bool t_loading = false;

gpu::GuestShader *ShaderFromHandle(u32 handleVa) {
  const u32 shaderVa = mem::try_load<u32>(handleVa);
  return shaderVa
             ? gpu::HostResourceHeap::FromGuest<gpu::GuestShader>(shaderVa)
             : nullptr;
}

// Caller holds g_mutex.
bool SnapshotTableLocked() {
  if (g_tableSnapshotted)
    return true;
  size_t resolved = 0;
  for (u32 tech = 0; tech < kTechniqueCount; ++tech) {
    for (u32 col = 0; col < kColumnCount; ++col) {
      for (u32 skin = 0; skin < kSkinCount; ++skin) {
        const u32 index = (tech * kColumnCount + col) * kSkinCount + skin;
        const u32 entryVa =
            addr::kShaderTable + index * u32(sizeof(ShaderTableEntry_t));
        gpu::GuestShader *vs = ShaderFromHandle(mem::try_field<u32>(
            entryVa, offsetof(ShaderTableEntry_t, vsHandle)));
        if (!vs || !vs->shaderCacheEntry)
          continue;
        gpu::GuestShader *ps = ShaderFromHandle(mem::try_field<u32>(
            entryVa, offsetof(ShaderTableEntry_t, psHandle)));
        auto &slot = g_slots[tech][col][skin];
        slot.vs = vs;
        slot.ps = ps;
        ++resolved;
      }
    }
  }
  if (resolved)
    g_tableSnapshotted = true;
  return g_tableSnapshotted;
}

// Base techniques a model can carry, and the variants each is remapped to.
constexpr u32 kTechLit = 0;
constexpr u32 kTechToon = 1;
constexpr u32 kTechGrassland = 3;
constexpr u32 kTechSSSOuter = 12;
constexpr u32 kTechSSSInner = 13;
constexpr u32 kTechDepth = 18;      // cmd-stream depth path
constexpr u32 kTechShadowNull = 24; // shadow-null caster
constexpr u32 kTechShadowNullGrass = 25;
constexpr u32 kTechGrasslandVariants[] = {19, 20};
constexpr u32 kTechToonVariants[] = {21, 22, 23}; // fur / nz specials
constexpr u32 kTechLightShadowVariants[] = {26, 27, 28, 29, 30, 31};

// Techniques a model with this base technique can be remapped to at draw time
// (Visual::RenderInfo::vf00 and bdSceneNodeProcessRenderCmds).
std::vector<u32> ReachableTechniques(u32 base) {
  std::vector<u32> t{base, kTechDepth};
  t.push_back(base == kTechGrassland ? kTechShadowNullGrass : kTechShadowNull);
  switch (base) {
  case kTechLit:
    for (u32 v : kTechLightShadowVariants)
      t.push_back(v);
    break;
  case kTechToon:
    for (u32 v : kTechToonVariants)
      t.push_back(v);
    break;
  case kTechGrassland:
    for (u32 v : kTechGrasslandVariants)
      t.push_back(v);
    break;
  case kTechSSSOuter:
    t.push_back(kTechSSSInner);
    break;
  default:
    break;
  }
  return t;
}

// Caller holds g_mutex and has a valid snapshot.
void EmitTechDeclLocked(u32 tech, const DeclRecord &d) {
  if (!g_emitted.insert(rex::hash_combine(d.decl->hash, tech)).second)
    return;

  const u8 family = kPSOFamilyOfTech[tech];
  for (const auto &g : g_psoTemplateGroups) {
    if (g.family != family)
      continue;
    for (u32 skin = 0; skin < kSkinCount; ++skin) {
      if (skin == 1 && !d.skinned)
        continue;
      const TableSlot &slot = g_slots[tech][g.column][skin];
      if (!slot.vs)
        continue;
      for (u32 c = 0; c < g.coreCount; ++c) {
        for (u32 cu = 0; cu < g.cullCount; ++cu) {
          for (u32 at = 0; at < g.alphaTestCount; ++at) {
            PipelineState p = g_psoTemplateCores[g.coreFirst + c];
            p.vertexShader = slot.vs;
            p.pixelShader = slot.ps;
            p.vertexDeclaration = d.decl;
            p.vertexStrides[0] = d.stride;
            p.cullMode = g.cullModes[cu];
            p.alphaTest = g.alphaTests[at];
            gpu::Video::PrecachePipeline(p, t_loading);
          }
        }
      }
    }
  }
}

// Caller holds g_mutex and has a valid snapshot.
void EmitAssetDeclLocked(const AssetInfo &asset, const DeclRecord &d) {
  for (const u32 vo : asset.requesters) {
    const auto it = g_modelTechs.find(vo);
    if (it == g_modelTechs.end())
      continue;
    for (const u32 tech : it->second)
      EmitTechDeclLocked(tech, d);
  }
}

// Caller holds g_mutex. Early boot loads run before the table is filled.
bool TrySnapshotLocked() {
  const bool was = g_tableSnapshotted;
  if (!SnapshotTableLocked())
    return false;
  if (!was) {
    for (const auto &[lm, asset] : g_assets)
      for (const DeclRecord &d : asset.decls)
        EmitAssetDeclLocked(asset, d);
  }
  return true;
}

} // namespace

void PSOPredictor::AttachTitle() {
  g_msaaWatch = cvars::Get().msaa.OnChange([](const i32 &now) {
    if (now != 0)
      Reemit();
  });
}

void PSOPredictor::DetachTitle() {
  g_msaaWatch.Reset();
  std::lock_guard<std::mutex> lock(g_mutex);
  for (auto &tech : g_slots)
    for (auto &col : tech)
      for (TableSlot &slot : col)
        slot = TableSlot{};
  g_tableSnapshotted = false;
  g_assets.clear();
  g_modelTechs.clear();
  g_modelAssets.clear();
  g_emitted.clear();
}

void PSOPredictor::OnModelTechniqueKnown(u32 visualVa, bool loadRequest) {
  if (!visualVa)
    return;

  const u32 tech = mem::try_field<u32>(
      visualVa, offsetof(VisualObject_t, baseTechnique), kTechniqueCount);
  const u32 toonMarker =
      mem::try_field<u32>(visualVa, offsetof(VisualObject_t, renderPass));
  if (tech >= kTechniqueCount) {
    static std::unordered_set<u32> s_badTech;
    std::lock_guard<std::mutex> lock(g_mutex);
    if (s_badTech.insert(tech).second)
      REXBD_WARN("pso_predict: model base technique {} out of range (vo=0x{:08X})",
              tech, visualVa);
    return;
  }
  std::vector<u32> reachable = ReachableTechniques(tech);
  if (toonMarker == kToonMarkerValue) {
    for (const u32 t : ReachableTechniques(1))
      if (std::find(reachable.begin(), reachable.end(), t) == reachable.end())
        reachable.push_back(t);
  }

  {
    std::lock_guard<std::mutex> lock(g_mutex);
    std::vector<u32> &techs = g_modelTechs[visualVa];
    if (loadRequest) {
      // Fresh load (or reused VA): drop stale techniques and asset links, and
      // the create hook right after re-links the new asset.
      techs.clear();
      g_modelAssets[visualVa].clear();
    }
    std::vector<u32> newTechs;
    for (const u32 t : reachable)
      if (std::find(techs.begin(), techs.end(), t) == techs.end()) {
        techs.push_back(t);
        newTechs.push_back(t);
      }

    if (!TrySnapshotLocked())
      return;
    for (const u32 lm : g_modelAssets[visualVa]) {
      const auto it = g_assets.find(lm);
      if (it == g_assets.end())
        continue;
      for (const u32 t : newTechs)
        for (const DeclRecord &d : it->second.decls)
          EmitTechDeclLocked(t, d);
    }
  }
}

void PSOPredictor::OnLoadModelCreated(u32 loadModelVa, u32 visualVa) {
  if (!loadModelVa || !visualVa)
    return;
  std::lock_guard<std::mutex> lock(g_mutex);
  AssetInfo &asset = g_assets[loadModelVa];
  if (std::find(asset.requesters.begin(), asset.requesters.end(), visualVa) ==
      asset.requesters.end())
    asset.requesters.push_back(visualVa);
  std::vector<u32> &links = g_modelAssets[visualVa];
  if (std::find(links.begin(), links.end(), loadModelVa) == links.end())
    links.push_back(loadModelVa);

  // Already-loaded asset (preload or shared): cross this model's closure with
  // the cached decls now, since no scene graph build will fire.
  if (asset.decls.empty() || !TrySnapshotLocked())
    return;
  const auto it = g_modelTechs.find(visualVa);
  if (it == g_modelTechs.end())
    return;
  for (const u32 tech : it->second)
    for (const DeclRecord &d : asset.decls)
      EmitTechDeclLocked(tech, d);
}

void PSOPredictor::OnLoadBegin(u32 loadModelVa) {
  t_loading = true;
  t_currentAssetVa = loadModelVa;
  if (loadModelVa) {
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto it = g_assets.find(loadModelVa);
    // A build firing for this LoadModel means its decls are about to be
    // (re)registered from scratch, so any cached decls belong to a previous
    // occupant of a reused VA and would cross wrong predictions. Requesters
    // stay: the current VO linked itself in OnLoadModelCreated already, and
    // stale VOs only re-emit crossings the g_emitted guard bounds.
    if (it != g_assets.end())
      it->second.decls.clear();
  }
}

void PSOPredictor::OnLoadEnd() {
  t_loading = false;
  t_currentAssetVa = 0;
}

void PSOPredictor::OnDeclRegistered(u32 slotVa, u8 stride) {
  if (!t_currentAssetVa)
    return;
  const u32 declVa =
      mem::try_field<u32>(slotVa, offsetof(VertexDeclSlot_t, decl));
  if (!declVa)
    return;
  auto *decl =
      gpu::HostResourceHeap::FromGuest<gpu::GuestVertexDeclaration>(declVa);
  if (!decl)
    return;

  const bool skinned = decl->Declares(gpu::D3DDeclUsage::kBlendWeight) ||
                       decl->Declares(gpu::D3DDeclUsage::kBlendIndices);

  std::lock_guard<std::mutex> lock(g_mutex);
  AssetInfo &asset = g_assets[t_currentAssetVa];
  for (const DeclRecord &d : asset.decls)
    if (d.decl == decl && d.stride == stride)
      return;
  const DeclRecord rec{decl, stride, skinned};
  asset.decls.push_back(rec);
  if (!TrySnapshotLocked())
    return;
  EmitAssetDeclLocked(asset, rec);
}

void PSOPredictor::Reemit() {
  std::lock_guard<std::mutex> lock(g_mutex);
  if (g_assets.empty())
    return;
  g_emitted.clear();
  if (!TrySnapshotLocked())
    return;
  for (const auto &[lm, asset] : g_assets)
    for (const DeclRecord &d : asset.decls)
      EmitAssetDeclLocked(asset, d);
}

} // namespace bd::engine

REX_MIDASM_HOOK(bdModelLoadBeginHook, (u32 loadModelVa)) {
  bd::engine::PSOPredictor::OnLoadBegin(loadModelVa);
}
REX_MIDASM_AT(bdModelLoadBeginHook, kbdModelLoadBeginHook, before, r30);

REX_MIDASM_HOOK(bdModelLoadRequestTechHook, (u32 visualVa)) {
  bd::engine::PSOPredictor::OnModelTechniqueKnown(visualVa, true);
}
REX_MIDASM_AT(bdModelLoadRequestTechHook, kbdModelLoadRequestTechHook, before,
              r3);

REX_MIDASM_HOOK(bdModelLoadAssetMapHook, (u32 loadModelVa, u32 visualVa)) {
  bd::engine::PSOPredictor::OnLoadModelCreated(loadModelVa, visualVa);
}
REX_MIDASM_AT(bdModelLoadAssetMapHook, kbdModelLoadAssetMapHook, before, r3,
              r31);

// After 'stw rX, 0xBB8(rBase)'.
REX_MIDASM_HOOK(bdTechAssignHook, (u32 visualVa)) {
  bd::engine::PSOPredictor::OnModelTechniqueKnown(visualVa, false);
}
REX_MIDASM_AT(bdTechAssignHook, kbdTechAssignHook_1, after, r31);
REX_MIDASM_AT(bdTechAssignHook, kbdTechAssignHook_2, after, r31);
REX_MIDASM_AT(bdTechAssignHook, kbdTechAssignHook_3, after, r31);
REX_MIDASM_AT(bdTechAssignHook, kbdTechAssignHook_4, after, r31);
REX_MIDASM_AT(bdTechAssignHook, kbdTechAssignHook_5, after, r3);
REX_MIDASM_AT(bdTechAssignHook, kbdTechAssignHook_6, after, r31);
REX_MIDASM_AT(bdTechAssignHook, kbdTechAssignHook_7, after, r25);
REX_MIDASM_AT(bdTechAssignHook, kbdTechAssignHook_8, after, r25);
REX_MIDASM_AT(bdTechAssignHook, kbdTechAssignHook_9, after, r25);
REX_MIDASM_AT(bdTechAssignHook, kbdTechAssignHook_10, after, r29);

REX_MIDASM_HOOK(bdModelLoadEndHook, ()) {
  bd::engine::PSOPredictor::OnLoadEnd();
}
REX_MIDASM_AT(bdModelLoadEndHook, kbdModelLoadEndHook, before);

// r3 is the slot hcgVertexDeclarationRegist returned, r31 the vertex stride.
REX_MIDASM_HOOK(bdSceneGraphPredictDeclHook, (u32 slotVa, u32 stride)) {
  bd::engine::PSOPredictor::OnDeclRegistered(slotVa, static_cast<u8>(stride));
}
REX_MIDASM_AT(bdSceneGraphPredictDeclHook, kbdSceneGraphPredictDeclHook, before,
              r3, r31);
