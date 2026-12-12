/**
 * @file    engine/d2anime/sel_mes_win_task.cpp
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 * @license     BSD 3-Clause - see LICENSE
 */
#include "engine/d2anime/sel_mes_win_task.h"

#include <cstddef>
#include <string_view>

#include <rex/assert.h>
#include <rex/ppc/hook.h>
#include <rex/ppc/stack.h>
#include <rex/types.h>

#include "core/i18n.h"
#include "core/logging.h"
#include "core/mem.h"
#include "engine/d2anime/anime_data.h"
#include "engine/d2anime/d2anime_task.h"

REX_IMPORT(__imp__SelMesWinTask_Create, CreateSelMes, u32(u32, u32));
REX_IMPORT(__imp__SelMesWinConfig_Init, InitSelMesConfig, void(u32));
REX_IMPORT(__imp__SelMesWinConfig_LoadStrings, LoadSelMesStrings,
           void(u32, u32, u32));

namespace bd::engine {

namespace {

struct SelMesWinTask_t {
  /* 0x000 */ u8 _pad000[0xDC8];
  /* 0xDC8 */ be_u32 confirmed;
  /* 0xDCC */ be_u32 canceled;
  /* 0xDD0 */ be_u32 commandSelect;
};
static_assert(offsetof(SelMesWinTask_t, confirmed) == 0xDC8);
static_assert(offsetof(SelMesWinTask_t, canceled) == 0xDCC);
static_assert(offsetof(SelMesWinTask_t, commandSelect) == 0xDD0);

// SelMesWin config blob passed to SelMesWinTask_Create. The body is opaque,
// only the trailing defaultSel field is written by the host.
struct SelMesWinConfig_t {
  u8 _pad000[0x2B0];
  be_u32 defaultSel;
};
static_assert(offsetof(SelMesWinConfig_t, defaultSel) == 0x2B0);
REX_STATIC_ASSERT_SIZE(SelMesWinConfig_t, 0x2B4);

} // namespace

bool SelMesWinTask::Create(const Task &parent, const char *q1, const char *q2,
                           const char *q3, const char *a1, const char *a2,
                           int defaultSel) {
  if (*this) {
    REXBD_WARN("sysmes already active, killing previous");
    Kill();
  }

  // Engine stores these as wchar_t, and LoadStrings reads them back by RBDEL_
  // name.
  const u32 parentTask = parent.Address();
  AnimeData vb = D2AnimeTask(parentTask).AnimeData();
  vb.SetText("RBDEL_SQ1", q1);
  vb.SetText("RBDEL_SQ2", q2 ? q2 : "");
  vb.SetText("RBDEL_SQ3", q3 ? q3 : "");
  vb.SetText("RBDEL_SA1",
             a1 ? std::string_view(a1)
                : std::string_view(I18N::Get().Text("common.yes")));
  vb.SetText("RBDEL_SA2", a2 ? std::string_view(a2)
                             : std::string_view(I18N::Get().Text("common.no")));

  // The call bridges address the PPC stack of the calling title thread.
  rex::ppc::StackFrame frame;

  const auto config = frame.Push<SelMesWinConfig_t>();
  const u32 configAddr = config.GetGuestAddress();

  InitSelMesConfig(configAddr);

  u32 prefixAddr = frame.PushString("RBDEL").GetGuestAddress();
  LoadSelMesStrings(configAddr, parentTask, prefixAddr);

  config->defaultSel = static_cast<u32>(defaultSel);

  *this = SelMesWinTask(CreateSelMes(parentTask, configAddr));

  if (!*this || !parent) {
    REXBD_ERROR("sysmes SelMesWinTask_Create gave no usable task");
    Reset();
    return false;
  }
  SetNotifyParent(parent);

  REXBD_DEBUG("sysmes created SelMesWinTask at 0x{:08X} (parent=0x{:08X})",
              Address(), parentTask);
  return true;
}

// A popup that no longer resolves reports done, so a screen waiting on one the
// engine has already torn down moves on.
bool SelMesWinTask::Poll() const {
  return !*this || ConfirmPressed() || Canceled();
}

bool SelMesWinTask::Confirmed() const {
  return ConfirmPressed() && SelectedAnswer() == 0;
}

bool SelMesWinTask::ConfirmPressed() const {
  const auto *self = Self<SelMesWinTask_t>();
  return self && static_cast<u32>(self->confirmed) != 0;
}

bool SelMesWinTask::Canceled() const {
  const auto *self = Self<SelMesWinTask_t>();
  return self && static_cast<u32>(self->canceled) != 0;
}

int SelMesWinTask::SelectedAnswer() const {
  const CommandSelectTask select = CommandSelect();
  if (!select)
    return -1;
  return select.CursorIndex();
}

CommandSelectTask SelMesWinTask::CommandSelect() const {
  const auto *self = Self<SelMesWinTask_t>();
  return CommandSelectTask(self ? static_cast<u32>(self->commandSelect) : 0);
}

void SelMesWinTask::Kill() {
  const u32 addr = Address();
  if (!addr)
    return;
  Task::Kill();
  REXBD_DEBUG("sysmes killed SelMesWinTask at 0x{:08X}", addr);
  Reset();
}

} // namespace bd::engine
