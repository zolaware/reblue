/**
 * @file    gpu/device_lost.cpp
 * @brief   Device removal detection and the one-shot report that follows.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "gpu/device.h"

#include <atomic>

#include <rex/app/app.h>

#include "core/logging.h"
#include "gpu/nri_interface.h"
#include "platform/platform.h"

namespace bd::gpu {

namespace {

std::atomic<bool> g_device_lost_reported{false};

} // namespace

bool ReportDeviceLostResult(nri::Result result, const char *context) {
  if (result != nri::Result::DEVICE_LOST)
    return false;
  if (g_device_lost_reported.exchange(true, std::memory_order_acq_rel))
    return true;

  REXBD_CRITICAL("graphics device removed (at {})", context);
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
      "The graphics device was lost. re:Blue has to close.\n\n"
      "See the log file for details.");
  rex::app::RequestShutdown(1);
  return true;
}

bool CheckDeviceRemoved(const char *context) {
  if (DeviceIsLost())
    return true;
  const auto &s = state();
  if (!s.device || !s.queue)
    return false;
  return ReportDeviceLostResult(
      NRIInterface::Get().QueueSubmit(*s.queue, nri::QueueSubmitDesc{}),
      context);
}

bool DeviceIsLost() {
  return g_device_lost_reported.load(std::memory_order_acquire);
}

} // namespace bd::gpu
