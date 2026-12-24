/**
 * @file    engine/map/map_task.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/map/map_task.h"

#include <cstddef>
#include <cstring>
#include <optional>
#include <string_view>

#include <rex/ppc/hook.h>
#include <rex/utility.h>

#include "core/logging.h"
#include "core/mem.h"
#include "engine/graphics/interp_track.h"
#include "engine/graphics/visual_object.h"

REX_IMPORT(__imp__PartsLocate__Create, PartsLocateCreate,
           u32(u32, u32, u32, u32, u32, u32, u32, u32));
REX_IMPORT(__imp__bdVisualObjectInitBones, VisualObjectInitBones, void(u32));
REX_IMPORT(__imp__bdInitPhysicalMemory, MatrixSetIdentity, void(u32));
REX_IMPORT(__imp__bdMatrixSetTranslation, MatrixSetTranslation,
           void(u32, f64, f64, f64));
REX_IMPORT(__imp__bdMatrixSetRotationYXZ, MatrixSetRotationYXZ,
           void(u32, f64, f64, f64));
REX_IMPORT(__imp__bdMatrixApplyScaling, MatrixApplyScaling,
           void(u32, f64, f64, f64));

namespace bd::engine {

namespace {

struct MapTask_t {
  /* 0x000 */ u8 _pad000[0x9E0];
  /* 0x9E0 */ be_u32 loadState;
  /* 0x9E4 */ u8 _pad9E4[0x1274 - 0x9E4];
  /* 0x1274 */ be_u32 partsHead;
};
static_assert(offsetof(MapTask_t, loadState) == 0x9E0);
static_assert(offsetof(MapTask_t, partsHead) == 0x1274);

struct PartsLocate_t {
  /* 0x000 */ u8 _pad000[0x6C];
  /* 0x06C */ be_u32 type;
  /* 0x070 */ be_u32 next;
  /* 0x074 */ u8 _pad074[0x04];
  /* 0x078 */ be_u32 visible;
  /* 0x07C */ u8 _pad07C[0x94 - 0x7C];
  /* 0x094 */ be_u32 inner;
};
static_assert(offsetof(PartsLocate_t, type) == 0x6C);
static_assert(offsetof(PartsLocate_t, next) == 0x70);
static_assert(offsetof(PartsLocate_t, visible) == 0x78);
static_assert(offsetof(PartsLocate_t, inner) == 0x94);

struct PartsModel_t {
  /* 0x000 */ u8 _pad000[0x850];
  /* 0x850 */ be_u32 visualObject;
  /* 0x854 */ u8 _pad854[0x868 - 0x854];
  /* 0x868 */ be_u32 mapBounds;
};
static_assert(offsetof(PartsModel_t, visualObject) == 0x850);
static_assert(offsetof(PartsModel_t, mapBounds) == 0x868);

// PartsDlt. The light blends while blendFrame is below blendFrames.
struct PartsDefaultLight_t {
  /* 0x000 */ u8 _pad000[0x8B8];
  /* 0x8B8 */ be_f32 ambient[3];
  /* 0x8C4 */ u8 _pad8C4[0x8C8 - 0x8C4];
  /* 0x8C8 */ be_f32 diffuse[3];
  /* 0x8D4 */ u8 _pad8D4[0x8F8 - 0x8D4];
  /* 0x8F8 */ be_f32 direction[2];
  /* 0x900 */ u8 _pad900[0xB6C - 0x900];
  /* 0xB6C */ be_i32 blendFrame;
  /* 0xB70 */ be_i32 blendFrames;
};
static_assert(offsetof(PartsDefaultLight_t, ambient) == 0x8B8);
static_assert(offsetof(PartsDefaultLight_t, diffuse) == 0x8C8);
static_assert(offsetof(PartsDefaultLight_t, direction) == 0x8F8);
static_assert(offsetof(PartsDefaultLight_t, blendFrame) == 0xB6C);
static_assert(offsetof(PartsDefaultLight_t, blendFrames) == 0xB70);

constexpr size_t kMatrixFloats = 16;

static_assert(sizeof(VisualObject_t::matrix) / sizeof(be_f32) == kMatrixFloats);

constexpr u32 kPartTypeModel = 0;
constexpr u32 kPartTypeDefaultLight = 9;
constexpr u32 kNoFlag = 0;
constexpr u32 kNoSecondText = 0;
constexpr u32 kMapLoadedState = 4;
constexpr u32 kVisible = 1;
constexpr u32 kNoBounds = 0;

constexpr u32 kMaxPartsWalk = 4096;
constexpr size_t kMaxPathChars = 200;

// The block AddModel builds for PartsLocate__Create, which copies both area
// words into the new part and reads the name and the text through their own
// arguments.
struct ModelDefinition_t {
  /* 0x000 */ be_u32 area[2];
  /* 0x008 */ u8 _pad008[0x10 - 0x08];
  /* 0x010 */ char name[0x30];
  /* 0x040 */ char text[0x1C0];
};
static_assert(offsetof(ModelDefinition_t, name) == 0x10);
static_assert(offsetof(ModelDefinition_t, text) == 0x40);
REX_STATIC_ASSERT_SIZE(ModelDefinition_t, 0x200);

constexpr u32 kBlockAlign = 16;

constexpr u32 kMatrixScratchBytes = kMatrixFloats * sizeof(f32);
constexpr u32 kMatrixScratchAlign = 16;

constexpr f32 kDegreesToRadians = 0.017453292f;

constexpr std::string_view kTextPrefix = "\tOBJECT\t\"";
constexpr std::string_view kTextSuffix = "\"\r\n";

class ScratchBlock : public rex::NonCopyable {
public:
  ScratchBlock()
      : address_(mem::SystemAlloc(sizeof(ModelDefinition_t), kBlockAlign)) {
    if (address_)
      mem::Zero(address_, sizeof(ModelDefinition_t));
  }
  ~ScratchBlock() {
    if (address_)
      mem::SystemFree(address_);
  }
  u32 Address() const { return address_; }

private:
  u32 address_ = 0;
};

u32 NextOf(u32 part) {
  const auto *node = mem::try_at<const PartsLocate_t>(part);
  return node ? static_cast<u32>(node->next) : 0;
}

struct HostState {
  u32 matrixScratch = 0;
};

std::optional<HostState> g_host;

u32 MatrixScratch() {
  if (!g_host->matrixScratch)
    g_host->matrixScratch =
        mem::SystemAlloc(kMatrixScratchBytes, kMatrixScratchAlign);
  return g_host->matrixScratch;
}

} // namespace

void PartsLocate::AttachTitle() { g_host.emplace(); }

void PartsLocate::DetachTitle() { g_host.reset(); }

bool PartsLocate::IsReady() const {
  return (Flags() & kTaskFlagInitialized) != 0;
}

PartsLocate PartsLocate::Next() const {
  const auto *self = Self<PartsLocate_t>();
  return PartsLocate(self ? static_cast<u32>(self->next) : 0);
}

bool PartsLocate::SetTransform(const ModelMatrix &matrix) {
  const auto *self = Self<const PartsLocate_t>();
  const auto *inner =
      self ? mem::try_at<const PartsModel_t>(static_cast<u32>(self->inner))
           : nullptr;
  const u32 object = inner ? static_cast<u32>(inner->visualObject) : 0;
  auto *visual = mem::try_at<VisualObject_t>(object);
  if (!visual || !mem::readable(object + offsetof(VisualObject_t, matrix),
                                sizeof(visual->matrix)))
    return false;
  for (size_t i = 0; i < kMatrixFloats; ++i)
    visual->matrix[i] = matrix[i];
  VisualObjectInitBones(object);
  return true;
}

bool PartsLocate::BuildTransform(const Vec3 &position, const Vec3 &rotation,
                                 const Vec3 &scale, ModelMatrix &out) {
  const u32 scratch = MatrixScratch();
  const be_f32 *words = mem::try_at<const be_f32>(scratch);
  if (!words || !mem::readable(scratch, kMatrixScratchBytes)) {
    REXBD_WARN("lua models: no engine memory for the matrix");
    return false;
  }

  MatrixSetIdentity(scratch);
  MatrixSetTranslation(scratch, position[0], position[1], position[2]);
  MatrixSetRotationYXZ(scratch, rotation[0] * kDegreesToRadians,
                       rotation[1] * kDegreesToRadians,
                       rotation[2] * kDegreesToRadians);
  MatrixApplyScaling(scratch, scale[0], scale[1], scale[2]);

  for (size_t i = 0; i < kMatrixFloats; ++i)
    out[i] = static_cast<f32>(words[i]);
  return true;
}

bool MapTask::IsLoaded() const {
  const auto *self = Self<const MapTask_t>();
  return self && (Flags() & kTaskFlagInitialized) &&
         static_cast<u32>(self->loadState) == kMapLoadedState;
}

PartsLocate MapTask::FirstPart() const {
  const auto *self = Self<const MapTask_t>();
  return PartsLocate(self ? static_cast<u32>(self->partsHead) : 0);
}

bool MapTask::Lists(const PartsLocate &part) const {
  const u32 target = part.Address();
  if (!target)
    return false;
  const auto *self = Self<const MapTask_t>();
  u32 node = self ? static_cast<u32>(self->partsHead) : 0;
  for (u32 n = 0; node && n < kMaxPartsWalk; ++n) {
    if (node == target)
      return true;
    node = NextOf(node);
  }
  return false;
}

u32 MapTask::DefaultLight() const {
  const auto *self = Self<const MapTask_t>();
  u32 node = self ? static_cast<u32>(self->partsHead) : 0;
  for (u32 n = 0; node && n < kMaxPartsWalk; ++n) {
    const auto *part = mem::try_at<const PartsLocate_t>(node);
    if (!part)
      return 0;
    if (static_cast<u32>(part->type) == kPartTypeDefaultLight)
      return part->inner;
    node = part->next;
  }
  return 0;
}

std::optional<AreaLight> MapTask::BlendingLight() const {
  const auto *light = mem::try_at<const PartsDefaultLight_t>(DefaultLight());
  if (!light || i32(light->blendFrame) >= i32(light->blendFrames))
    return std::nullopt;
  AreaLight out;
  ReadFloats(light->ambient, out.ambient, 3);
  ReadFloats(light->diffuse, out.diffuse, 3);
  ReadFloats(light->direction, out.direction, 2);
  return out;
}

void MapTask::SetLight(const AreaLight &in) {
  auto *light = mem::try_at<PartsDefaultLight_t>(DefaultLight());
  if (!light)
    return;
  WriteFloats(light->ambient, in.ambient, 3);
  WriteFloats(light->diffuse, in.diffuse, 3);
  WriteFloats(light->direction, in.direction, 2);
}

PartsLocate MapTask::AddModel(const std::string &enginePath,
                              const std::string &name, std::string &why) {
  std::string text;
  text.reserve(kTextPrefix.size() + enginePath.size() + kTextSuffix.size());
  text.append(kTextPrefix).append(enginePath).append(kTextSuffix);
  if (text.size() > sizeof(ModelDefinition_t::text) ||
      name.size() >= sizeof(ModelDefinition_t::name)) {
    why = "the model path is too long";
    return {};
  }

  const ScratchBlock block;
  if (!block.Address()) {
    why = "no engine memory for the model definition";
    return {};
  }
  auto *definition =
      mem::readable(block.Address(), sizeof(ModelDefinition_t))
          ? mem::try_at<ModelDefinition_t>(block.Address())
          : nullptr;
  if (!definition) {
    why = "the model definition could not be written";
    return {};
  }
  std::memcpy(definition->name, name.data(), name.size());
  std::memcpy(definition->text, text.data(), text.size());
  const u32 area = block.Address() + offsetof(ModelDefinition_t, area);
  const u32 namePtr = block.Address() + offsetof(ModelDefinition_t, name);
  const u32 textPtr = block.Address() + offsetof(ModelDefinition_t, text);

  const u32 part =
      PartsLocateCreate(Address(), kPartTypeModel, namePtr, kNoFlag, area,
                        textPtr, static_cast<u32>(text.size()), kNoSecondText);
  auto *node = mem::try_at<PartsLocate_t>(part);
  if (!node) {
    why = "the engine did not create the model";
    return {};
  }
  node->visible = kVisible;
  if (auto *inner = mem::try_at<PartsModel_t>(static_cast<u32>(node->inner)))
    inner->mapBounds = kNoBounds;
  return PartsLocate(part);
}

bool MapTask::RemovePart(PartsLocate part) {
  if (!Lists(part))
    return false;
  const u32 target = part.Address();
  const u32 after = NextOf(target);
  auto *self = Self<MapTask_t>();
  if (static_cast<u32>(self->partsHead) == target) {
    self->partsHead = after;
  } else {
    u32 node = static_cast<u32>(self->partsHead);
    for (u32 n = 0; node && n < kMaxPartsWalk; ++n) {
      const u32 next = NextOf(node);
      if (next == target) {
        if (auto *prev = mem::try_at<PartsLocate_t>(node))
          prev->next = after;
        break;
      }
      node = next;
    }
  }
  if (!part.IsDead())
    part.Kill();
  return true;
}

bool MapTask::ModelPath(const std::string &in, std::string &out,
                        std::string &why) {
  if (in.empty()) {
    why = "the model path is empty";
    return false;
  }
  if (in.size() > kMaxPathChars) {
    why = "the model path is too long";
    return false;
  }
  if (in.find("..") != std::string::npos) {
    why = "the model path may not contain '..'";
    return false;
  }
  out.clear();
  for (const char c : in) {
    const auto byte = static_cast<u8>(c);
    if (c == '"' || c == ':' || byte < 0x20 || byte == 0x7F) {
      why = "the model path has a character that is not allowed";
      return false;
    }
    out.push_back(c == '/' ? '\\' : c);
  }
  return true;
}

} // namespace bd::engine
