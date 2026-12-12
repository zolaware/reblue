/**
 * @file    engine/menus/encyclopedia_menu.cpp
 * @brief   Camp Encyclopedia integration - a sixth entry opening the
 *          achievement viewer, plus its row in the Items screen's pane.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "core/i18n.h"
#include "core/logging.h"
#include "engine/d2anime/anime_mouse.h"
#include "engine/d2anime/d2anime.h"
#include "engine/menus/achievements_layout.h"
#include "engine/menus/achievements_menu.h"
#include "engine/menus/camp_diary_main_task.h"
#include "engine/menus/camp_item_main_task.h"

#include <optional>
#include <string>

#include <rex/ppc/context.h>
#include <rex/types.h>
#include <rex/ppc/midasm.h>

// The engine spells this menu 'dia' / Diary throughout, so the engine symbol
// names below keep that spelling. The English release calls it the
// Encyclopedia, which is the name used for everything of ours.
namespace bd::engine {

namespace {

// The stock strip is 0..4 and the dispatch chain already routes >= 5 to a dead
// branch, so 5 is ours by construction.
constexpr u32 kAchievementsEntryId = u32(EncyclopediaGeometry::kAchievementsRow);

constexpr u32 kTopScreenIndex = 0;
constexpr u32 kSpellScreenIndex = 7;
constexpr u32 kSpellTransIndex = 13;

constexpr u32 kItemCategoryIndex = 1;

constexpr const char *kPaneGateVar = "DiaryAlpha";

// The first wait clears the Items screen's entry animation. The shorter one
// spaces the two viewer screens so neither hits the other's child loads.
constexpr int kPreloadDelayFrames = 40;
constexpr int kPreloadStepFrames = 8;

// Which of the row's four chains is open. Only one draws at a time, and the
// rest sit on a frame start that never arrives.
enum class TabGate { Hidden, Top, Fade, Slide, Sub };

class Encyclopedia {
public:
  static Encyclopedia &Get() {
    static Encyclopedia s;
    return s;
  }

  void Reset() {
    menu_.Abandon();
    rowTask_ = D2AnimeTask();
    rowGate_ = TabGate::Hidden;
    rowAdded_ = false;
    preloadDelay_ = kPreloadDelayFrames;
    diary_ = CampDiaryMainTask();
    previewTask_ = D2AnimeTask();
    previewVisible_ = false;
    item_ = CampItemMainTask();
  }

  bool Dispatch(u32 entryId, u32 &nextState) {
    if (entryId != kAchievementsEntryId)
      return false;

    if (diary_) {
      menu_.Create(diary_);
      // Our own transition redraws all six rows itself.
      UpdateRowGate(TabGate::Hidden, {});
    }

    nextState = static_cast<u32>(CampDiaryState::Achievements);
    return true;
  }

  bool Update(u32 diaryVA, u32 &nextState) {
    // The task is rebuilt per visit and the allocator hands back the same
    // address, so re-entry is detected by identity.
    if (diary_.Rebind(diaryVA)) {
      rowAdded_ = false;
      // The row died with the old parent, so drop the handle without touching
      // engine memory that is already freed. The viewer's own screens hang off
      // the Items task and outlive this one, so they are not abandoned here.
      rowTask_ = D2AnimeTask();
      rowGate_ = TabGate::Hidden;
      REXBD_DEBUG("encyclopedia Diary task 0x{:08X} up", diaryVA);
    }

    auto menu = diary_.TopMenu();
    if (menu) {
      // Checked every frame, not appended once: the screen's own list builders
      // destroy every entry and clear the vector, and a vanished entry keeps
      // drawing while the cursor can no longer reach it.
      const int entries = menu.EntryCount();
      if (entries > 0 && entries <= static_cast<int>(kAchievementsEntryId)) {
        menu.AddEntryData(kAchievementsEntryId, 1);

        // Only once: the grid survives a ResetAndRebuild, so regrowing it every
        // time the entries are rebuilt would walk the strip off the screen.
        if (menu.RowCount() <= static_cast<int>(kAchievementsEntryId))
          menu.GrowGridByOneRow();
      }
    }

    if (!rowAdded_ && menu) {
      AchievementsMenu::RegisterVFS();

      rowTask_ = D2AnimeTask::Load(
          diary_,
          (std::string(AchievementsMenu::kDiaryDir) + "l_dia_ach_tab.csv")
              .c_str(),
          D2AnimeTask::Reveal::Held);
      if (!rowTask_)
        REXBD_ERROR("encyclopedia sixth row Load failed");

      rowAdded_ = true;
    }

    const CampDiaryState state = diary_.State();
    UpdateRowForState(state);

    if (state != CampDiaryState::Achievements) {
      // Left by some other route, the camp teardown at 0x822F7744 say, so the
      // screen goes with it.
      if (menu_.IsActive())
        menu_.Close();
      return false;
    }

    if (!menu_.IsActive()) {
      menu_.Create(diary_);
      if (!menu_.IsActive()) {
        REXBD_ERROR("encyclopedia achievement viewer Create failed");
        // Enter(1) brings the top screen back before this call returns, so the
        // row has to be on the same frame or the strip comes up five rows deep.
        UpdateRowGate(TabGate::Top, {});
        nextState = static_cast<u32>(CampDiaryState::Top);
        return true;
      }
    }

    menu_.Update();

    if (menu_.IsClosing()) {
      menu_.Close();
      UpdateRowGate(TabGate::Top, {});
      nextState = static_cast<u32>(CampDiaryState::Top);
      return true;
    }

    return false;
  }

  // The Encyclopedia pane is five window/tex/message triplets inside
  // L_itm_cate.csv rather than a screen of its own, so the sixth is a sibling
  // anime following that CSV's gate variable.
  void Preview(u32 itemVA) {
    if (item_.Rebind(itemVA)) {
      previewTask_ = D2AnimeTask();
      previewVisible_ = false;
      preloadDelay_ = kPreloadDelayFrames;
      // The viewer's screens died with the old Items task.
      menu_.Abandon();
    }

    D2AnimeTask cate = item_.Screen(kItemCategoryIndex);
    if (!cate)
      return;

    if (!previewTask_) {
      AchievementsMenu::RegisterVFS();
      previewTask_ = D2AnimeTask::Load(
          item_,
          (std::string(AchievementsMenu::kDiaryDir) + "l_dia_ach_prev.csv")
              .c_str(),
          D2AnimeTask::Reveal::Held);
      if (!previewTask_) {
        REXBD_ERROR("encyclopedia preview row Load failed");
        return;
      }
      REXBD_DEBUG(
          "encyclopedia preview row 0x{:08X} alongside L_itm_cate 0x{:08X}",
          previewTask_.Address(), cate.Address());
    }

    // Our row is a task of its own, so it follows the pane's gate variable
    // rather than a visibility flag the pane does not have.
    float gate = 0.0f;
    if (cate.IsVisible()) {
      if (const std::optional<f32> v = cate.AnimeData().Float(kPaneGateVar))
        gate = *v;
    }
    const bool paneUp = gate > 0.0f;

    // Re-applied every frame rather than only while the pane is up: the label
    // has to be in the VarBag before the row's first drawn frame, and engine
    // async init clears it. The gate goes in as an alpha because every cell of
    // the pane draws at DiaryAlpha, and a sixth one held at 255 would pop in
    // whole.
    auto &prev = AchievementsPreviewLayout::Get();
    prev.label.set(I18N::Get().Text("achv.entry"));
    prev.alpha.set(gate);
    prev.SyncVars(previewTask_.AnimeData());

    if (previewTask_.IsReady() && previewTask_.IsVisible() != paneUp)
      previewTask_.SetVisibleAndPlay(paneUp);

    if (paneUp != previewVisible_) {
      previewVisible_ = paneUp;
      REXBD_DEBUG("encyclopedia pane up={} ({}={}), row visible={}",
                  paneUp, kPaneGateVar, gate, previewTask_.IsVisible());
    }

    // The viewer's two screens are built here, one per frame, while the Items
    // screen is still up: loading them from the Encyclopedia task puts them
    // inside its entry animation and stutters the open.
    if (!menu_.IsActive()) {
      if (preloadDelay_ > 0) {
        --preloadDelay_;
      } else {
        menu_.Preload(item_);
        preloadDelay_ = kPreloadStepFrames;
      }
    }
  }

private:
  // Opens one of the row's chains and, while a stock transition is running,
  // puts the row on that transition's own frame. The row is loaded as a
  // sibling of every screen rather than a node in one's anime tree, so nothing
  // else would give it a timeline.
  void UpdateRowGate(TabGate gate, const D2AnimeTask &clock) {
    // Not before the parse: shown early, the row draws its half-loaded widgets.
    if (!rowTask_ || !rowTask_.IsReady())
      return;

    if (gate != TabGate::Hidden) {
      // Re-applied every frame: engine async init resets template vars.
      auto &row = AchievementsRowLayout::Get();
      row.top.set(gate == TabGate::Top ? 1.0 : -1.0);
      row.fade.set(gate == TabGate::Fade ? 1.0 : -1.0);
      row.slide.set(gate == TabGate::Slide ? 1.0 : -1.0);
      row.sub.set(gate == TabGate::Sub ? 1.0 : -1.0);
      row.label.set(I18N::Get().Text("achv.entry"));
      row.SyncVars(rowTask_.AnimeData());
    }

    const bool wantVisible = gate != TabGate::Hidden;
    if (gate != rowGate_ || rowTask_.IsVisible() != wantVisible) {
      rowGate_ = gate;
      // Rewinds the chain the new gate opens, so the guard keeps it to one
      // call.
      rowTask_.SetVisibleAndPlay(wantVisible);
      // The seek below is the only thing that may move the timeline: the row
      // has to sit on the transition's frame, not one the engine advanced on
      // its own.
      rowTask_.SetAnimSpeed(0.0f);
    }

    if (gate == TabGate::Hidden)
      return;

    float frame = 1.0f;
    if (clock)
      frame = clock.AnimTime();
    rowTask_.SetAnimTime(frame);
  }

  // The row belongs to whichever screen the Encyclopedia is showing, so the
  // gate follows the state machine, not the top screen's visibility, which
  // lags a frame behind every transition.
  void UpdateRowForState(CampDiaryState state) {
    TabGate gate = TabGate::Hidden;
    D2AnimeTask clock;

    switch (state) {
    case CampDiaryState::Top: {
      D2AnimeTask top = diary_.Screen(kTopScreenIndex);
      if (top && top.IsVisible())
        gate = TabGate::Top;
      break;
    }
    case CampDiaryState::Transition: {
      const u32 index = diary_.TransScreen();
      clock = diary_.Screen(index);
      if (clock) {
        // Only the Spell Record keeps the strip. The other four transitions
        // fade it out where it stands.
        gate = index == kSpellTransIndex ? TabGate::Slide : TabGate::Fade;
      }
      break;
    }
    case CampDiaryState::Mgc: {
      D2AnimeTask mgc = diary_.Screen(kSpellScreenIndex);
      if (mgc && mgc.IsVisible())
        gate = TabGate::Sub;
      break;
    }
    default:
      break;
    }

    UpdateRowGate(gate, clock);
  }

  AchievementsMenu menu_;
  D2AnimeTask rowTask_;
  TabGate rowGate_ = TabGate::Hidden;
  bool rowAdded_ = false;
  int preloadDelay_ = kPreloadDelayFrames;
  CampDiaryMainTask diary_;

  D2AnimeTask previewTask_;
  bool previewVisible_ = false;
  CampItemMainTask item_;
};

} // namespace

void CampDiaryMainTask::DetachTitle() { Encyclopedia::Get().Reset(); }

} // namespace bd::engine

// r3 is the confirmed entry id. Returning true jumps the engine into the same
// transition its own five entries take, with our state in r4.
REX_MIDASM_BRANCH(bdEncyclopediaAchievementsDispatchHook, (u32 entryId, PPCRegister &r4)) {
  return bd::engine::Encyclopedia::Get().Dispatch(entryId, r4.u32);
}
REX_MIDASM_AT(bdEncyclopediaAchievementsDispatchHook,
              kbdEncyclopediaAchievementsDispatchHook, before,
              kbdEncyclopediaAchievementsDispatchHook_Target, r3, r4);

// r31 is Camp::Diary::MainTask. Keeps the sixth row present and drives the
// viewer while our state is current. Returns true only to leave, with the
// target state in r4.
REX_MIDASM_BRANCH(bdEncyclopediaAchievementsUpdateHook, (u32 diaryVA, PPCRegister &r4)) {
  return bd::engine::Encyclopedia::Get().Update(diaryVA, r4.u32);
}
REX_MIDASM_AT(bdEncyclopediaAchievementsUpdateHook,
              kbdEncyclopediaAchievementsUpdateHook, before,
              kbdEncyclopediaAchievementsUpdateHook_Target, r31, r4);

// The L_dia_adv and L_dia_btl pages and the detail pages read Confirm and
// Cancel through bdInputCheckButton with no focused AnimeMenu. Without this
// mark the menu bindings are not live on them.
REX_MIDASM_HOOK(bdCampDiaryPageInputHook, ()) {
  bd::engine::MenuMouse::Get().MarkInputOwned(bd::engine::InputOwner::Menu);
}
REX_MIDASM_AT(bdCampDiaryPageInputHook, kbdCampDiaryPageInputHook_1, before);
REX_MIDASM_AT(bdCampDiaryPageInputHook, kbdCampDiaryPageInputHook_2, before);
REX_MIDASM_AT(bdCampDiaryPageInputHook, kbdCampDiaryPageInputHook_3, before);
REX_MIDASM_AT(bdCampDiaryPageInputHook, kbdCampDiaryPageInputHook_4, before);

REX_MIDASM_HOOK(bdCampEncyclopediaPreviewHook, (u32 itemVA)) {
  bd::engine::Encyclopedia::Get().Preview(itemVA);
}
REX_MIDASM_AT(bdCampEncyclopediaPreviewHook, kbdCampEncyclopediaPreviewHook,
              before, r31);
