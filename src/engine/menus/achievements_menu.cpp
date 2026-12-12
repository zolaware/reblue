/**
 * @file    engine/menus/achievements_menu.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "engine/menus/achievements_menu.h"

#include "core/i18n.h"
#include "core/logging.h"
#include "engine/achievements/achievements.h"
#include "engine/menus/achievements_layout.h"
#include "engine/sound/sfx.h"
#include "engine/text/game_text.h"

#include <format>
#include <string>
#include <vector>

#include <rex/ppc/hook.h>

REX_IMPORT(__imp__bdTaskTreeIsInitialized, TaskTreeIsInitialized, u32(u32));

namespace bd::engine {

namespace {

constexpr const char *kMenuMount = "ui:achievements-menu";

// The HostMainTask layout slots of S_dia_top_ach.csv and L_dia_ach.csv, and
// the menu slot of the list.
constexpr size_t kTransitionScreen = 0;
constexpr size_t kListScreen = 1;
constexpr size_t kListMenu = 0;

// Last resort only: the wait is on the transition's own anime frame, so this
// bounds the case where the anime is not advancing at all, which means it is
// not drawing either and there is nothing to wait for.
constexpr int kIntroFrameBudget = 45;

// How long the right-hand pane takes to arrive once the strip has settled.
// stock record screens fade their own content in over the tail of the
// transition. Ours cannot, because the transition and the list both draw the
// strip and overlapping them would blend it twice.
constexpr float kFadeFrames = 6.0f;

} // namespace

void AchievementsMenu::RegisterVFS() {
  // Exactly once per process: FileSystem::Add bumps the overlay revision, and
  // the next engine directory enumeration then rebuilds the whole index (120k
  // keys across the shipped packs), costing a second at the Encyclopedia open.
  // Nothing is lost by registering once, since the providers below run at read
  // time, so each CSV is regenerated from its live layout object every time.
  if (registered_)
    return;

  // One VFS key per icon, so the catalog has to be known here. Two of the three
  // callers reach this before anything reads the list, and an empty catalog
  // means the runtime is not up yet, so leave it unregistered and retry.
  const auto &rows = Achievements::Get().Rows().empty()
                         ? Achievements::Get().Reload()
                         : Achievements::Get().Rows();
  if (rows.empty()) {
    REXBD_WARN("achv catalog empty, deferring VFS registration");
    return;
  }

  // Served from the stock Encyclopedia directory so the screen's relative
  // references, dia_str_xx.u16 and res\icon_* and the row template, resolve the
  // same way the disc's own sibling CSVs do.
  LayoutMount mount(kDiaryDir);
  mount.Add("l_dia_ach.csv", &AchievementsLayout::Get())
      .Add("s_dia_top_ach.csv", &AchievementsTransitionLayout::Get())
      .Add("l_dia_ach_row.csv", &AchievementRowTemplate::Screen())
      .Add("l_dia_ach_tab.csv", &AchievementsRowLayout::Get())
      .Add("l_dia_ach_prev.csv", &AchievementsPreviewLayout::Get());

  // Beside every CSV that draws it, since a tex path resolves against the CSV
  // that names it. Decoded on first read, so this costs nothing until a list
  // is opened.
  for (const auto &dir : Achievements::kIconDirs)
    mount.AddRaw(Achievements::IconKey(dir), [] {
      const std::vector<u8> *blob = Achievements::Get().IconAtlas();
      return blob ? *blob : std::vector<u8>();
    });

  mount.Publish(kMenuMount);
  registered_ = true;
}

void AchievementsMenu::Preload(const Task &parent) {
  if (Layout(kListScreen))
    return;
  // The list went with the Diary task when Create loaded it there before this
  // finished, so both screens start over.
  if (LayoutCount() > kListScreen)
    HostMainTask::Close();

  if (!Intro()) {
    // Before the CSVs are generated: the transition names our own strip row.
    GameText::Get().SyncLocale();
    Achievements::Get().Reload();

    auto &intro = AchievementsTransitionLayout::Get();
    intro.Title.set(I18N::Get().Text("achv.title"));
    intro.rowLabel.set(I18N::Get().Text("achv.entry"));

    RegisterVFS();

    Load(parent, {}, {{kListScreen, AchievementsLayout::Get().AchvList.name}});
    const std::string csv = std::string(kDiaryDir) + "s_dia_top_ach.csv";
    if (AddLayout(parent, csv.c_str(), Need::Optional)) {
      intro.SyncVars(Intro().AnimeData());
      // The list screen waits for the next call: eleven child anime arrived
      // on this frame already.
      return;
    }
    REXBD_WARN("achv transition load failed, the screen will pop in");
  }

  const std::string csv = std::string(kDiaryDir) + "l_dia_ach.csv";
  if (!AddLayout(parent, csv.c_str())) {
    REXBD_ERROR("achv LoadAsync failed");
    HostMainTask::Close();
    return;
  }

  // Decoded here rather than on the frame the list first draws: the row
  // template names the atlas, so 49 PNG decodes plus a 512x1024 tiling pass
  // would otherwise hit the handover from the transition.
  Achievements::Get().IconAtlas();

  REXBD_DEBUG("achv preloaded: list 0x{:08X}, transition 0x{:08X}",
              Layout(kListScreen).Address(), Intro().Address());
}

D2AnimeTask AchievementsMenu::Intro() const {
  return Layout(kTransitionScreen);
}

void AchievementsMenu::ResetViewer() {
  SetState(State::INTRO);
  active_ = false;
  Cursor().Reset();
  intro_frames_ = 0;
  fade_ = 0.0f;
  filled_ = false;
}

void AchievementsMenu::Create(const Task &parent) {
  ResetViewer();

  // Twice: Preload takes one screen per call, and opening before the frame it
  // would have reached the list on must not leave us without one.
  Preload(parent);
  Preload(parent);
  if (!Layout(kListScreen))
    return;

  // Camp::Diary::MainTask's Exit has just hidden L_dia.csv, which owns the
  // left column, the header, the divider and the record strip, so the
  // transition has to be up the same frame or all four pop out at once. It is
  // already parsed, so this only starts its clock.
  Intro().SetVisibleAndPlay(true);

  active_ = true;
  REXBD_DEBUG("achv opened, child task at 0x{:08X}",
              Layout(kListScreen).Address());
}

void AchievementsMenu::Close() {
  // Hidden, not closed through HostMainTask::Close. Both are left loaded and
  // the list menu with them, so the next visit skips DiscoverMenu's entry
  // build too. Preload only rebuilds them when the Items task itself goes away
  // and Abandon releases the handles.
  Hide();
  ResetViewer();

  REXBD_DEBUG("achv closed");
}

// Not gated on active_: the handles outlive a closed viewer, and a stale one
// would block the reload for the whole of the next Encyclopedia visit.
void AchievementsMenu::Abandon() {
  HostMainTask::Reset();
  ResetViewer();

  REXBD_DEBUG("achv abandoned with the host task");
}

// The engine's own transition state waits on the finished flag, which AnimeData
// raises only for an anime with a length, and ours parses as endless. The
// anime frame counter tracks the animation instead, and it counts drawn
// frames, so it holds at any refresh rate.
bool AchievementsMenu::IntroFinished() {
  if (!Intro())
    return true;
  if (Intro().AnimTime() >=
      static_cast<float>(AchievementsTransitionLayout::kEndFrame))
    return true;
  if (Intro().IsAnimFinished())
    return true;
  return ++intro_frames_ >= kIntroFrameBudget;
}

// The same screen played backwards, which is how the engine leaves every stock
// record screen: Exit seeks the transition to its last frame and flips the rate
// negative (0x822FA3A8 and friends). Frame 1 is the top screen's own picture,
// so handing back to the engine there matches exactly what Enter(1) draws.
void AchievementsMenu::StartOutro() {
  SetState(State::OUTRO);
  intro_frames_ = 0;
  fade_ = 0.0f;

  Menu(kListMenu).SetVisibleAndPlay(false);
  Layout(kListScreen).SetVisibleAndPlay(false);

  if (!Intro()) {
    SetState(State::CLOSING);
    return;
  }

  intro_speed_ = Intro().AnimSpeed();
  // SetVisibleAndPlay rewinds to frame 1 and resets the chains, so the seek has
  // to follow it, not precede it.
  Intro().SetVisibleAndPlay(true);
  Intro().SetAnimTime(
      static_cast<float>(AchievementsTransitionLayout::kEndFrame));
  Intro().SetAnimSpeed(-intro_speed_);

  REXBD_DEBUG("achv outro from anime frame {} at speed {}",
           Intro().AnimTime(), Intro().AnimSpeed());
}

// Stopped here rather than by the engine: AnimeData__AdvanceFrame only clamps a
// reversed timeline at frame 1 when the anime has a length, and ours is
// endless, so it would keep counting down into negative frames.
bool AchievementsMenu::OutroFinished() {
  if (!Intro())
    return true;
  if (Intro().AnimTime() <= 1.0f)
    return true;
  return ++intro_frames_ >= kIntroFrameBudget;
}

// The entries are rebuilt on every visit. The config menu can reload the
// catalog while the list stays loaded.
bool AchievementsMenu::DiscoverMenu() {
  if (!IsReady() && Init() != InitStatus::Ready)
    return false;
  if (filled_)
    return true;

  // AnimeMenu_UpdateTemplateVisuals applies item variables only once the row
  // templates have run their Init (0x8217EBAC). RebuildVisibleItems clears
  // needsRebuild either way, and a fill before then leaves the rows blank.
  AnimeMenu list = Menu(kListMenu);
  const Task rows = list.FirstChild();
  if (rows && !TaskTreeIsInitialized(rows.Address()))
    return false;
  AchievementRowTemplate::FillEntries(list);
  filled_ = true;

  REXBD_DEBUG("achv filled list at 0x{:08X}", list.Address());
  return true;
}

void AchievementsMenu::Transition(State next) {
  SetState(next);
  Cursor().Reset();

  auto &layout = AchievementsLayout::Get();
  layout.Title.set(I18N::Get().Text("achv.title"));
  // The redrawn record strip names our own row from the same key the top
  // screen's sixth row uses.
  layout.rowLabel.set(I18N::Get().Text("achv.entry"));

  layout.Summary.set(Achievements::Get().SummaryLine());

  if (next == State::FADE_IN) {
    // Shown here for the first time: Create hides it so it can parse behind
    // the transition, and this restarts its anime clock at frame 1.
    Layout(kListScreen).SetVisibleAndPlay(true);
    Focus(kListMenu);
    REXBD_DEBUG("achv state -> FADE_IN");
  }
}

void AchievementsMenu::UpdateRowDesc(int cursor) {
  const auto &rows = Achievements::Get().Rows();
  auto &layout = AchievementsLayout::Get();

  const auto lines = AnimeData::WrapText(
      cursor >= 0 && cursor < static_cast<int>(rows.size()) ? rows[cursor].desc
                                                            : std::string(),
      kDescLine.fontW, f32(AchievementRowTemplate::kScreenRowW), 2);
  layout.RowDesc0.set(lines.empty() ? std::string() : lines[0]);
  layout.RowDesc1.set(lines.size() > 1 ? lines[1] : std::string());
}

// The list is read-only, so B is the only input it takes. Cue and transition
// both fire on the press, as the Spell Record's cancel branch does in one
// instruction pair (0x822F7858).
void AchievementsMenu::HandleList() {
  if (!CheckAction(Action::Cancel))
    return;
  SoundEffect::Play(SoundEffect::kCancel);
  StartOutro();
}

// Runs from the Diary task's own update (0x822F7670), off the title task that
// ConfigMenu::Update is welded to. The walk (0x8212A380) updates a task before
// its children and a parent's children in creation order. A list preloaded
// under the Items task updates before the Diary task, and one loaded under
// the Diary task after it.
void AchievementsMenu::Update() { HostMainTask::Update(); }

void AchievementsMenu::Step() {
  if (Current() == State::INTRO) {
    // Re-applied every frame for the same reason the list's template vars are:
    // engine async init clears them.
    if (Intro())
      AchievementsTransitionLayout::Get().SyncVars(Intro().AnimeData());
    // Found while the strip is still walking, so the handover costs no frame of
    // its own. The screen has been parsed since Preload.
    DiscoverMenu();
    if (!IntroFinished())
      return;
    // Both draw the strip, divider, header and icon at the same coordinates,
    // so swapping them in one frame shows nothing. Hidden rather than killed:
    // leaving is the same screen played backwards.
    REXBD_DEBUG("achv transition ran {} frames (anime frame {}, length {})",
             intro_frames_, Intro().AnimTime(), Intro().AnimLength());
    Intro().SetVisibleAndPlay(false);
    SetState(State::INIT);
  }

  if (Current() == State::INIT) {
    if (!DiscoverMenu())
      return;
    Transition(State::FADE_IN);
  }

  if (Current() == State::OUTRO) {
    if (Intro())
      AchievementsTransitionLayout::Get().SyncVars(Intro().AnimeData());
    if (!OutroFinished())
      return;
    REXBD_DEBUG("achv outro ran {} frames (anime frame {})", intro_frames_,
             Intro().AnimTime());
    Intro().SetAnimSpeed(intro_speed_);
    Intro().SetVisibleAndPlay(false);
    SetState(State::CLOSING);
    return;
  }

  if (Current() == State::CLOSING)
    return;

  // Engine async init resets the active flag. It is re-applied every frame.
  AnimeMenu list = Menu(kListMenu);
  list.SetActive(true);
  Achievements::Get().SyncIconAtlas();

  // FADE_IN and LIST keep the same screen up. Only the alpha ramp and whether
  // input is read differ. There is no ramp the other way: the stock record
  // screens are hidden outright on the frame their reverse transition starts.
  if (Current() == State::FADE_IN) {
    fade_ += 1.0f / kFadeFrames;
    if (fade_ >= 1.0f) {
      fade_ = 1.0f;
      SetState(State::LIST);
      REXBD_DEBUG("achv state -> LIST");
    }
    auto &layout = AchievementsLayout::Get();
    layout.ListAlpha.set(255.0 * fade_);
    layout.DescAlpha.set(200.0 * fade_);
    AchievementRowTemplate::SetFade(list, fade_);
  }

  Cursor().Poll(list, [&](int c) { UpdateRowDesc(c); });

  AchievementsLayout::Get().SyncVars(Layout(kListScreen).AnimeData());

  if (Current() == State::LIST)
    HandleList();
}

} // namespace bd::engine
