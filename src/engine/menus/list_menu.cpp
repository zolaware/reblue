/**
 * @file    engine/menus/list_menu.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/menus/list_menu.h"

#include <algorithm>
#include <string_view>

#include "core/i18n.h"
#include "core/logging.h"
#include "engine/input/actions.h"
#include "engine/script/message_record.h"
#include "engine/script/script.h"
#include "engine/sound/sfx.h"
#include "engine/text/game_text.h"

namespace bd::engine {

namespace {

constexpr const char *kMount = "ui:lua-list";
constexpr const char *kCSVDir = "d2anime\\reblue\\";
constexpr const char *kListCSV = "l_list.csv";
constexpr const char *kRowCSV = "l_list_row.csv";
constexpr const char *kMenuName = "ListMenu";

// The list screen's geometry and style. The disc values are the camp item
// list's.
struct ListDefaults {
  // Disc, d2anime\L_itm_itmbtn.csv: the row pos is 40 tall at pri 2, Name
  // sits at pos.y+7 in 21x27, and Count at pos.x+370 (w-12), pos.y+10 in
  // 18x18.
  int rowH = 40, rowPri = 2;
  int labelY = 7, labelFontW = 21, labelFontH = 27;
  int valueY = 10, valueFont = 18, valueInset = 12;
  // Disc, d2anime\camp\itm\L_itm_slt.csv SltItem: 445 spread over 10 rows,
  // and the cursor 5 left of the rows (235 against 240).
  int rowStride = 45, cursorInset = 5;
  // Disc, d2anime\L_ftr.csv over its pos y 606: caps at pos.y+14 in 64x64,
  // labels at pos.y+16 in 27x30, each 44 (A) and 45 (B) right of its cap.
  int footerIconY = 620, footerIconSize = 64;
  int footerLabelY = 622, footerFontW = 27, footerFontH = 30;
  int footerALabelGap = 44, footerBLabelGap = 45;

  // reblue's own.
  int listX = 230, listY = 125, rowW = 800, labelX = 16;
  int panelX = 190, panelY = 20, panelW = 900, panelH = 700;
  int titleX = 230, titleY = 45;
  int ruleX = 210, ruleY = 105, ruleW = 860;
  int descX = 230, descY = 548, descW = 800, descH = 64;
  int descLineX = 245, descLine0Y = 553, descLine1Y = 579;
  int descFontW = 20, descFontH = 24;
  int footerAIconX = 250, footerBIconX = 450;
};
constexpr ListDefaults kList{};
static_assert(kList.listX + kList.rowW + 25 <= kList.panelX + kList.panelW);

// The A press that opened the list may still read as down.
constexpr int kConfirmIgnoreFrames = 12;
constexpr int kLoadFrameLimit = 600;

// The two prompts, in the order ListMenu labels them.
constexpr size_t kFooterConfirm = 0, kFooterCancel = 1;

// The camp item list row (L_itm_itmbtn.csv) without its icon: the window the
// engine drives through WndType, the name, and a count column in the number
// font that the shop price column also uses.
class ListRowTemplate final : public ToggleRowTemplate {
public:
  ListRowTemplate()
      : ToggleRowTemplate(kList.listX, kList.listY, kList.rowW, kList.rowH,
                          kList.rowPri) {
    wndType.set("BTN01_OF");
  }

  BD_ANIME_VAR(vString, Value, "");

protected:
  void declareVars(CsvBuilder &b) override {
    b.var(Value);
    ToggleRowTemplate::declareVars(b);
  }

  MsgOrg rowLabel() const override {
    MsgOrg m = ToggleRowTemplate::rowLabel();
    m.offsetX = kList.labelX;
    m.offsetY = kList.labelY;
    m.fontW = kList.labelFontW;
    m.fontH = kList.labelFontH;
    m.priorityExpr = "pos.pri-0.5";
    return m;
  }

  void buildValue(CsvBuilder &b) override {
    MsgOrg m = rowLabel();
    m.offsetX = kList.rowW - kList.valueInset;
    m.offsetY = kList.valueY;
    m.fontW = kList.valueFont;
    m.fontH = kList.valueFont;
    m.contentVar = Value.name();
    m.font = "highway";
    m.posType = "right";
    b.comment(kColsMessage).message(m);
  }
};

class ListLayout final : public AnimeLayout {
public:
  vFloat start{"start", 1.0};
  vFloat alpha{"alpha", 255.0};
  BD_ANIME_VAR(vString, Title, "");
  BD_ANIME_VAR(vString, Desc0, "");
  BD_ANIME_VAR(vString, Desc1, "");
  HostFtrTask footer{{{{BD_UV_VAR("FtrAUv"), Action::Confirm},
                       "FtrA",
                       kList.footerAIconX,
                       kList.footerAIconX + kList.footerALabelGap},
                      {{BD_UV_VAR("FtrBUv"), Action::Cancel},
                       "FtrB",
                       kList.footerBIconX,
                       kList.footerBIconX + kList.footerBLabelGap}},
                     {kList.footerIconY, kList.footerIconSize,
                      kList.footerLabelY, kList.footerFontW,
                      kList.footerFontH}};

  MenuOrg list{.name = kMenuName,
               .x = kList.listX,
               .y = kList.listY,
               .w = kList.rowW,
               .h = (int(ListMenu::kWindowRows) - 1) * kList.rowStride +
                    kList.rowH,
               .priority = 3,
               .startCurX = kList.listX - kList.cursorInset,
               .startCurY = kList.listY + kList.rowH / 2,
               .curDir = "RIGHT",
               .itemW = kList.rowW,
               .itemH = kList.rowH,
               .itemAlpha = 128,
               .itemOnType = "BTN01_ON",
               .itemOffType = "BTN01_OF",
               .rows = int(ListMenu::kWindowRows),
               .cols = 1,
               .defaultItem = 0,
               .templateCSV = kRowCSV};

  void build(CsvBuilder &b) override {
    const auto desc = [](int y, const char *var) {
      return MsgOrg{.frameStart = "start",
                    .x = kList.descLineX,
                    .y = y,
                    .fontW = kList.descFontW,
                    .fontH = kList.descFontH,
                    .priority = 1,
                    .contentVar = var};
    };

    b.comment("variable definitions").vars(start, alpha);
    b.vars(Title, Desc0, Desc1);
    footer.DeclareVars(b);
    b.blank();

    b.comment("panel behind the whole screen").comment(kColsWindow);
    b.window(WndOrg{.frameStart = "start",
                    .x = kList.panelX,
                    .y = kList.panelY,
                    .w = kList.panelW,
                    .h = kList.panelH,
                    .priority = 5,
                    .wndTypeVar = nullptr,
                    .wndTypeLiteral = "BTN01_OF",
                    .alpha = 200,
                    .r = 30,
                    .g = 50,
                    .b = 120});
    b.blank().comment("description box");
    b.window(WndOrg{.frameStart = "start",
                    .x = kList.descX,
                    .y = kList.descY,
                    .w = kList.descW,
                    .h = kList.descH,
                    .priority = 2,
                    .wndTypeVar = nullptr,
                    .wndTypeLiteral = "BTN01_OF",
                    .alpha = 125});
    b.blank().comment("thin rule under the title").comment(kColsFrame);
    b.frame(FrameOrg{.frameStart = "start",
                     .x = kList.ruleX,
                     .y = kList.ruleY,
                     .w = kList.ruleW,
                     .h = 2,
                     .priority = 4,
                     .alphaRef = "alpha-127"});
    b.blank();

    b.comment("list").comment(kColsMenu).menu(list).blank();

    b.comment(kColsMessage)
        .message(MsgOrg{.frameStart = "start",
                        .x = kList.titleX,
                        .y = kList.titleY,
                        .fontW = 43,
                        .fontH = 48,
                        .priority = 0,
                        .contentVar = Title.name()})
        .message(desc(kList.descLine0Y, Desc0.name()))
        .message(desc(kList.descLine1Y, Desc1.name()))
        .blank();

    footer.Build(b);
  }
};

ListLayout &ListScreen() {
  static ListLayout layout;
  return layout;
}

ListRowTemplate &ListRow() {
  static ListRowTemplate row;
  return row;
}

// Exactly once per process: adding a mount invalidates the VFS directory index.
void RegisterVFS() {
  static bool registered = false;
  if (registered)
    return;
  LayoutMount(kCSVDir)
      .Add(kListCSV, &ListScreen())
      .Add(kRowCSV, &ListRow())
      .Publish(kMount);
  registered = true;
}

} // namespace

ListMenu &ListMenu::Get() {
  static ListMenu instance;
  return instance;
}

void ListMenu::Open(const Task &parent, Spec spec) {
  Close();

  spec_ = std::move(spec);
  const size_t count = spec_.rows.size();
  if (count == 0) {
    SetState(State::Cancelled);
    return;
  }

  bool altered = false;
  const auto clean = [&](std::string_view text) {
    return MessageRecord::DrawableText(text, false, &altered);
  };
  title_ = clean(spec_.title);
  GameText::Get().SyncLocale();
  confirm_ = clean(spec_.confirm);
  cancel_ = clean(spec_.cancel);
  confirmDefault_ =
      spec_.confirm.empty() ? I18N::Get().Text("footer.select") : std::string();
  cancelDefault_ =
      spec_.cancel.empty() ? I18N::Get().Text("footer.back") : std::string();
  labels_.reserve(count);
  values_.reserve(count);
  for (const Row &row : spec_.rows) {
    labels_.push_back(clean(row.label));
    values_.push_back(clean(row.value));
  }
  descriptions_.assign(count, Lines{});
  cached_.assign(count, false);
  if (altered)
    REXBD_WARN("list text had characters the menu cannot draw, which were "
               "dropped or shown as ?");

  picked_ = -1;
  frames_ = 0;
  shown_ = -1;
  ListScreen().footer.Invalidate();

  RegisterVFS();
  const std::string csv = std::string(kCSVDir) + kListCSV;
  if (!Load(parent, {csv.c_str()}, {{0, ListScreen().list.name}},
            kLoadFrameLimit)) {
    REXBD_WARN("list screen did not load");
    SetState(State::Cancelled);
    return;
  }
  SetState(State::Open);
}

void ListMenu::Close() {
  HostMainTask::Close();
  spec_ = Spec();
  title_.clear();
  confirm_.clear();
  cancel_.clear();
  confirmDefault_.clear();
  cancelDefault_.clear();
  labels_.clear();
  values_.clear();
  descriptions_.clear();
  cached_.clear();
  SetState(State::Idle);
}

void ListMenu::Reset() {
  HostMainTask::Reset();
  spec_ = Spec();
  title_.clear();
  confirm_.clear();
  cancel_.clear();
  confirmDefault_.clear();
  cancelDefault_.clear();
  labels_.clear();
  values_.clear();
  descriptions_.clear();
  cached_.clear();
  SetState(State::Idle);
  picked_ = -1;
  frames_ = 0;
  ListScreen().footer.Reset();
  shown_ = -1;
  released_ = false;
}

ListMenu::State ListMenu::Finish(State result) {
  SetState(result);
  return result;
}

ListMenu::State ListMenu::Update() {
  if (Current() != State::Open)
    return Current();
  HostMainTask::Update();
  return Current();
}

void ListMenu::Step() {
  if (!Layout(0)) {
    REXBD_WARN("list screen is gone, closing the list");
    Finish(State::Cancelled);
    return;
  }
  if (!IsReady()) {
    switch (Init()) {
    case InitStatus::Failed:
      REXBD_WARN("list screen did not finish loading, closing the list");
      Finish(State::Cancelled);
      return;
    case InitStatus::Waiting:
      return;
    case InitStatus::Ready:
      Prepare();
      break;
    }
  }
  if (!Menu(0)) {
    REXBD_WARN("list menu is gone, closing the list");
    Finish(State::Cancelled);
    return;
  }
  Run();
}

void ListMenu::Prepare() {
  AnimeMenu menu = Menu(0);
  const int count = static_cast<int>(spec_.rows.size());
  menu.ResetAndRebuild();
  for (int i = 0; i < count; ++i) {
    menu.AddEntryData(i, spec_.rows[i].enabled);
    menu.SetItemString(i, ListRow().name.name(), labels_[i]);
    menu.SetItemString(i, ListRow().Value.name(), values_[i]);
  }

  Reveal();
  Focus(0);

  if (spec_.start > 0 && spec_.start < count) {
    const int rows = static_cast<int>(kWindowRows);
    menu.SetScrollOffset(
        static_cast<u16>(std::max(0, std::min(spec_.start, count - rows))));
    menu.SetCursorIndex(spec_.start);
  }

  released_ = false;
  frames_ = 0;
}

void ListMenu::Describe(int index) {
  shown_ = index;
  if (cached_[index])
    return;
  cached_[index] = true;
  const std::string text =
      spec_.description ? spec_.description(index) : std::string();
  const auto lines = AnimeData::WrapText(
      text, kList.descFontW,
      f32(kList.descW - 2 * (kList.descLineX - kList.descX)), 2);
  descriptions_[index] = {
      MessageRecord::DrawableText(lines.empty() ? std::string() : lines[0],
                                  false),
      MessageRecord::DrawableText(lines.size() > 1 ? lines[1] : std::string(),
                                  false)};
}

void ListMenu::Run() {
  ListLayout &screen = ListScreen();
  screen.footer.Update(Layout(0));
  AnimeMenu menu = Menu(0);
  menu.SetActive(true);

  const int count = static_cast<int>(spec_.rows.size());
  Cursor().Poll(menu, spec_.rows.size(), [&](int index) { Describe(index); });

  AnimeData bag = Layout(0).AnimeData();
  bag.SetTextU16(screen.Title.name(), title_);
  if (confirmDefault_.empty())
    screen.footer.SetLabel(bag, kFooterConfirm, confirm_);
  else
    screen.footer.SetLabel(bag, kFooterConfirm, confirmDefault_);
  if (cancelDefault_.empty())
    screen.footer.SetLabel(bag, kFooterCancel, cancel_);
  else
    screen.footer.SetLabel(bag, kFooterCancel, cancelDefault_);
  const Lines blank{};
  const Lines &lines = shown_ >= 0 && shown_ < count ? descriptions_[shown_] : blank;
  bag.SetTextU16(screen.Desc0.name(), lines[0]);
  bag.SetTextU16(screen.Desc1.name(), lines[1]);

  if (CheckAction(Action::Cancel)) {
    SoundEffect::Play(SoundEffect::kCancel);
    Finish(State::Cancelled);
    return;
  }

  // A press still held from before the list opened repeats, so confirm waits
  // for the button to be seen up once.
  if (!ActionHeld(Action::Confirm))
    released_ = true;
  if (++frames_ <= kConfirmIgnoreFrames || !released_ ||
      !CheckAction(Action::Confirm))
    return;
  const int index = menu.CursorIndex();
  if (index < 0 || index >= count)
    return;
  if (!spec_.rows[index].enabled) {
    SoundEffect::Play(SoundEffect::kDisabled);
    return;
  }
  SoundEffect::Play(SoundEffect::kOpen);
  picked_ = index;
  Finish(State::Picked);
}

} // namespace bd::engine
