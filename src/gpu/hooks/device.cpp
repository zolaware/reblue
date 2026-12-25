/**
 * @file    gpu/hooks/device.cpp
 * @brief   Device lifecycle and per-frame device calls:
 *          Direct3D_CreateDevice, which allocates and seeds the guest
 *          D3DDevice struct while NRI holds the real swapchain,
 *          Reset/SetResolution, Clear, Swap, the occlusion query, and the
 *          no-op stubs for device calls the host renderer does not model.
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include <cstring>

#include <rex/ppc/hook.h>
#include <rex/memory.h>
#include <rex/memory/mapped_ptr.h>
#include <rex/kernel/title_runtime.h>
#include <rex/types.h>

#include "core/logging.h"
#include "core/mem.h"
#include "gpu/d3d.h"
#include "gpu/device.h"
#include "gpu/host_heap.h"
#include "gpu/occlusion.h"
#include "gpu/output.h"

namespace {

bool (*g_sparseFrame)() = nullptr;

// Z is in f1 and still takes the r8 slot, so Stencil is r9.
u32 D3DDevice_Clear_hook(u32 /*device*/, u32 /*count*/, u32 /*rects*/,
                         u32 flags, u32 color, f64 z, u32 stencil,
                         u32 /*edram_clear*/) {
  bd::gpu::Video::Clear(flags, color, float(z), stencil);
  return 0;
}

// pFrontBuffer is the resolved finished frame.
u32 D3DDevice_Swap_hook(u32 /*device*/, u32 front_buffer_va,
                        u32 /*pParameters*/) {
  auto *front_buffer =
      bd::gpu::HostResourceHeap::FromGuest<bd::gpu::GuestTexture>(
          front_buffer_va);
  if (g_sparseFrame && g_sparseFrame())
    bd::gpu::Video::SkipPresent();
  else
    bd::gpu::Video::Present(front_buffer);
  return 0;
}

constexpr u32 kIssueEnd = 1;
constexpr u32 kIssueBegin = 2;

u32 D3DQuery_Issue_hook(u32 /*pThis*/, u32 dwIssueFlags) {
  if (dwIssueFlags == kIssueBegin) {
    bd::gpu::Occlusion::Begin();
  } else if (dwIssueFlags == kIssueEnd) {
    bd::gpu::Occlusion::End();
  }
  return 0;
}

u32 D3DQuery_GetData_hook(u32 /*pThis*/, rex::memory::MappedPtr<u8> pData, u32 size,
                          u32 /*flags*/) {
  // BD reads a 64-bit count from dwords 0 and 3, and a nonzero dword 3 turns
  // the flare black.
  if (pData && size >= 16) {
    auto *q = reinterpret_cast<be_u32 *>(static_cast<u8 *>(pData));
    q[0] = bd::gpu::Occlusion::Count();
    q[1] = 0;
    q[2] = 0;
    q[3] = 0;
    if (size > 16)
      std::memset(static_cast<u8 *>(pData) + 16, 0, size - 16);
  } else if (pData && size) {
    std::memset(static_cast<u8 *>(pData), 0, size);
  }
  return 0;
}

constexpr u32 kGuestDeviceSize = bd::gpu::kD3DDeviceAllocSize;

template <size_t N>
void CopyDispatchTable(u32 table_addr, be_u32 (&getCall)[N],
                       be_u32 (&setCall)[N]) {
  const auto *table = bd::mem::at<const be_u32>(table_addr);
  if (!table)
    return;
  for (size_t i = 0; i < N; ++i) {
    getCall[i] = table[i * 3 + 0];
    setCall[i] = table[i * 3 + 1];
  }
}

constexpr u32 kBlendControlNoBlend = 0x00010001;

void SeedDeviceRenderState(u32 device_guest) {
  auto *device = bd::mem::at<bd::gpu::D3DDevice>(device_guest);
  if (!device)
    return;
  device->rbBlendControl0 = kBlendControlNoBlend;
  device->rbBlendControl1 = kBlendControlNoBlend;
  device->rbBlendControl2 = kBlendControlNoBlend;
  device->rbBlendControl3 = kBlendControlNoBlend;
}

u32 Direct3D_CreateDevice_hook(u32 /*adapter*/, u32 /*deviceType*/,
                               u32 /*focusWindow*/, u32 /*behaviorFlags*/,
                               u32 /*presentParams*/, MappedU32 outDevice) {
  const u32 device_guest = bd::mem::SystemAlloc(kGuestDeviceSize, 0x100);
  bd::mem::Zero(device_guest, kGuestDeviceSize);
  auto *device = bd::mem::at<bd::gpu::D3DDevice>(device_guest);
  if (device) {
    CopyDispatchTable(bd::gpu::addr::kRenderStateTable,
                      device->m_GetRenderStateCall,
                      device->m_SetRenderStateCall);
    CopyDispatchTable(bd::gpu::addr::kSamplerStateTable,
                      device->m_GetSamplerStateCall,
                      device->m_SetSamplerStateCall);
  }

  SeedDeviceRenderState(device_guest);

  if (device) {
    device->viewport.Width = static_cast<u32>(bd::gpu::kDesignCanvasWidth);
    device->viewport.Height = static_cast<u32>(bd::gpu::kDesignCanvasHeight);
    device->viewport.MaxZ = 1.0f;
  }

  if (outDevice) {
    *outDevice = device_guest;
  }
  return 0;
}

constexpr u32 kPresentParamsConfigDword = 17;

// Writes the fields D3D::InitializePresentationParameters writes.
u32 D3DDevice_SetResolution_hook(rex::memory::MappedPtr<bd::gpu::D3DDevice> device,
                                 MappedU32 params) {
  if (!device || !params)
    return 0;

  const u32 width = params[0];
  const u32 height = params[1];
  const u32 cfg = params[kPresentParamsConfigDword];

  device->resolutionWidth = width;
  device->resolutionHeight = height;
  device->resolutionWidthDup = width;
  device->resolutionConfig = cfg;

  std::memcpy(device->presentParams, params.GetHostPtr(),
              sizeof(device->presentParams));
  device->resolutionApplied |= 0x10;

  return 0;
}

u32 D3DDevice_ReleaseThreadOwnership_hook() { return 0; }

void D3DDevice_SetShaderGPRAllocation_hook() {}

} // namespace

namespace bd::gpu {

void Video::SetSparseFrameTest(bool (*test)()) { g_sparseFrame = test; }

} // namespace bd::gpu

REX_HOOK(Direct3D_CreateDevice, Direct3D_CreateDevice_hook);
REX_HOOK(D3DDevice_Reset, D3DDevice_SetResolution_hook);
REX_HOOK(D3DDevice_Clear, D3DDevice_Clear_hook);
REX_HOOK(D3DDevice_Swap, D3DDevice_Swap_hook);
REX_HOOK(D3DQuery_Issue, D3DQuery_Issue_hook);
REX_HOOK(D3DQuery_GetData, D3DQuery_GetData_hook);

REX_HOOK(D3DDevice_ReleaseThreadOwnership,
         D3DDevice_ReleaseThreadOwnership_hook);

REX_STUB(D3DDevice_SetGammaRamp_1);
REX_STUB(D3DDevice_SetGammaRamp_0);
REX_STUB(D3DDevice_SetGammaRamp);
REX_STUB_RETURN(XGSurfaceSize, 0);
REX_STUB_RETURN(D3DDevice_SetRingBufferParameters, 0);
REX_STUB_RETURN(D3DDevice_RingBufferAlloc, 0);
REX_STUB_RETURN(D3DDevice_RingBufferFlush, 0);
REX_STUB_RETURN(D3DDevice_RingBufferSubmitBatch, 0);
REX_STUB_RETURN(D3DDevice_RingBufferWaitForSpace, 0);
REX_STUB_RETURN(D3DDevice_RingBufferPollReady, 1);
REX_HOOK(D3DDevice_SetShaderGPRAllocation,
         D3DDevice_SetShaderGPRAllocation_hook);
REX_STUB(D3DDevice_BlockUntilIdle);
REX_STUB(D3D__ResetAllState);
REX_STUB(D3D__SetSurfaceInfo);
REX_STUB(D3DDevice_BeginZPass);
REX_STUB(D3DDevice_EndZPass);
REX_STUB(D3DDevice_SetScreenExtentQueryMode);
