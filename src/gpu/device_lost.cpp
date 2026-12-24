/**
 * @file    gpu/device_lost.cpp
 * @brief   Device removal detection: how each backend notices, and the one-shot
 *          report that follows.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/device.h"

#include <atomic>
#include <format>

#include <rex/app/app.h>
#if defined(REBLUE_D3D12)
#include "core/windows_lean.h"

#include <d3d12.h>
#endif

#include "core/logging.h"
#include "platform/platform.h"

namespace bd::gpu {

namespace {

#if defined(REBLUE_D3D12)
const char *DeviceRemovedReasonName(long hr) {
  switch (static_cast<unsigned long>(hr)) {
  case 0x887A0005ul:
    return "DXGI_ERROR_DEVICE_REMOVED";
  case 0x887A0006ul:
    return "DXGI_ERROR_DEVICE_HUNG";
  case 0x887A0007ul:
    return "DXGI_ERROR_DEVICE_RESET";
  case 0x887A0020ul:
    return "DXGI_ERROR_DRIVER_INTERNAL_ERROR";
  case 0x887A0001ul:
    return "DXGI_ERROR_INVALID_CALL";
  case 0x80070057ul:
    return "E_INVALIDARG";
  default:
    return "unknown";
  }
}
#else
constexpr i32 kVkErrorDeviceLost = -4;
#endif

// Latched once, process-wide, so only the first detector reports + terminates.
std::atomic<bool> g_device_lost_reported{false};

// Shared tail once a backend has confirmed the loss. Always returns true, so a
// detector can tail-call it.
bool ReportDeviceLost(const char *context, const char *reason, u32 code) {
  // First detector wins, and the rest just see "lost" and bail without a second
  // dialog.
  bool expected = false;
  if (!g_device_lost_reported.compare_exchange_strong(
          expected, true, std::memory_order_acq_rel)) {
    return true;
  }

  REXBD_CRITICAL("graphics device removed (at {}): {:#010x} ({})",
              context ? context : "?", code, reason);
  // Before the dialog: this is the only window in which the runtime still holds
  // the breadcrumb and page fault data for the dead device. NRI logs them
  // through the message callback.
  nri::DeviceLostDump dump{};
  if (nri::nriReportDeviceLostInfo(*state().device, dump) !=
      nri::Result::SUCCESS)
    REXBD_WARN("No device lost diagnostics from this device");
  rex::log::Flush();
  bd::platform::HostUI::ShowFatal(
      "Graphics Device Lost",
      std::format("The graphics device was lost. re:Blue has to close.\n\n"
                  "Reason: {} ({:#010x})\n\n"
                  "See the log file for details.",
                  reason, code));
  rex::app::RequestShutdown(1);
  return true;
}

} // namespace

#if defined(REBLUE_D3D12)
bool CheckDeviceRemoved(const char *context) {
  if (g_device_lost_reported.load(std::memory_order_acquire))
    return true;

  auto &s = state();
  if (!s.device)
    return false; // no device yet, nothing to lose
  auto *device = static_cast<ID3D12Device *>(
      NRIInterface::Get().GetDeviceNativeObject(s.device.get()));
  const long hr = device->GetDeviceRemovedReason();
  if (hr == 0 /*S_OK*/)
    return false; // device healthy, caller's failure is OOM/other

  return ReportDeviceLost(context, DeviceRemovedReasonName(hr),
                          static_cast<u32>(hr));
}

bool ReportDeviceLostResult(nri::Result result, const char *context) {
  if (result != nri::Result::DEVICE_LOST)
    return false;
  return CheckDeviceRemoved(context) ||
         ReportDeviceLost(context, "DXGI_ERROR_DEVICE_REMOVED",
                          static_cast<u32>(DXGI_ERROR_DEVICE_REMOVED));
}
#else
// Vulkan has no removed reason to poll. A loss shows only in a call's result,
// which ReportDeviceLostResult receives.
bool CheckDeviceRemoved(const char * /*context*/) { return DeviceIsLost(); }

bool ReportDeviceLostResult(nri::Result result, const char *context) {
  return result == nri::Result::DEVICE_LOST &&
         ReportDeviceLost(context, "VK_ERROR_DEVICE_LOST",
                          static_cast<u32>(kVkErrorDeviceLost));
}
#endif

bool DeviceIsLost() {
  return g_device_lost_reported.load(std::memory_order_acquire);
}

} // namespace bd::gpu
