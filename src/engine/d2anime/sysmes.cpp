/**
 * @file    engine/d2anime/sysmes.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause - see LICENSE
 */
#include "engine/d2anime/sysmes.h"
#include "core/logging.h"
#include "engine/d2anime/anime_data.h"
#include "engine/d2anime/d2anime_task.h"
#include "engine/task.h"

#include <cstddef>

#include <rex/ppc/hook.h>
#include <rex/ppc/stack.h>
#include <rex/kernel/thread_state.h>
#include <rex/types.h>
#include "core/memory_helpers.h"

REX_IMPORT(__imp__NormMesWinTask_Create, CreateNormMes, u32(u32, u32));
REX_IMPORT(__imp__NormMesWinConfig_Init, InitNormMesConfig, void(u32));
REX_IMPORT(__imp__NormMesWinConfig_LoadStrings, LoadNormMesStrings,
           void(u32, u32, u32));

namespace {

// NormMesWin config blob passed to NormMesWinTask_Create, copied into the
// task there. Opaque: NormMesWinConfig_Init and LoadStrings fill it.
struct NormMesWinConfig_t {
  u8 _pad000[0x1AC];
};
REX_STATIC_ASSERT_SIZE(NormMesWinConfig_t, 0x1AC);

} // namespace

namespace bd::engine {

bool NormMesWinTask::Show(const Task &parent, std::string_view line1,
                          std::string_view line2, std::string_view line3) {
  if (*this && shown1_ == line1 && shown2_ == line2 && shown3_ == line3)
    return true;
  Kill();

  const u32 parentTask = parent.Address();

  AnimeData vb = D2AnimeTask(parentTask).AnimeData();
  vb.SetText("RBNOT_S1", line1);
  vb.SetText("RBNOT_S2", line2);
  vb.SetText("RBNOT_S3", line3);

  // The call bridges address the PPC stack of the calling title thread.
  rex::ppc::StackFrame frame;

  const u32 configAddr = frame.Push<NormMesWinConfig_t>().GetGuestAddress();

  InitNormMesConfig(configAddr);

  u32 prefixAddr = frame.PushString("RBNOT").GetGuestAddress();
  LoadNormMesStrings(configAddr, parentTask, prefixAddr);

  Task::operator=(Task(CreateNormMes(parentTask, configAddr)));
  if (!*this) {
    REXBD_ERROR("sysmes NormMesWinTask_Create gave no usable task");
    return false;
  }

  shown1_ = line1;
  shown2_ = line2;
  shown3_ = line3;
  REXBD_DEBUG("sysmes created NormMesWinTask at 0x{:08X} (parent=0x{:08X})",
              Address(), parentTask);
  return true;
}

void NormMesWinTask::Kill() {
  const u32 addr = Address();
  if (!addr)
    return;
  Task::Kill();
  Task::Reset();
  shown1_.clear();
  shown2_.clear();
  shown3_.clear();
}

void NormMesWinTask::Reset() {
  Task::Reset();
  shown1_.clear();
  shown2_.clear();
  shown3_.clear();
}

void SysMesVars::Emit(CsvBuilder &b) {
  b.blank()
      .comment("sysmes confirmation dialog variables")
      .vars(sq1, sq2, sq3, sa1, sa2, fs, ln)
      .pos(ps)
      .pos(ofs)
      .vars(wcl, ecl, fcl)
      .blank()
      .comment("sysmes notice window variables")
      .vars(s1, s2, s3, noticeFs, noticeLn)
      .pos(noticePs)
      .vars(noticeWcl, noticeEcl, noticeFcl);
}

} // namespace bd::engine
