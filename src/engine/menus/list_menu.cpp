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
#include "engine/sfx.h"

namespace bd::engine {

namespace {

constexpr const char *kMount = "ui:lua-list";
constexpr const char *kCSVDir = "d2anime\\reblue\\";
constexpr const char *kListCSV = "l_list.csv";
constexpr const char *kRowCSV = "l_list_row.csv";
constexpr const char *kMenuName = "ListMenu";

// The camp item list's own geometry: 40px rows on a 45px stride, and the
// cursor sitting 5px left of the rows.
constexpr int kListX = 230, kListY = 125;
constexpr int kRowW = 800, kRowH = 40, kRowStride = 45;
constexpr int kLabelX = 16, kLabelY = 7, kLabelFontW = 21, kLabelFontH = 27;
constexpr int kValueY = 10, kValueFont = 18, kValueInset = 12;
constexpr int kRowPri = 2;

constexpr int kPanelX = 190, kPanelY = 20, kPanelW = 900, kPanelH = 700;
constexpr int kTitleX = 230, kTitleY = 45;
constexpr int kRuleX = 210, kRuleY = 105, kRuleW = 860;
constexpr int kDescX = 230, kDescY = 548, kDescW = 800, kDescH = 64;
constexpr int kDescLineX = 245, kDescLine0Y = 553, kDescLine1Y = 579;
constexpr int kDescFontW = 20, kDescFontH = 24;
static_assert(kListX + kRowW + 25 <= kPanelX + kPanelW);

// The stock footer's own cells, offset into this panel.
constexpr int kFooterIconY = 620, kFooterIconSize = 64;
constexpr int kFooterLabelY = 622, kFooterFontW = 27, kFooterFontH = 30;
constexpr int kFooterAIconX = 250, kFooterALabelX = 294;
constexpr int kFooterBIconX = 450, kFooterBLabelX = 495;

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
      : ToggleRowTemplate(kListX, kListY, kRowW, kRowH, kRowPri) {
    wndType.set("BTN01_OF");
  }

  BD_ANIME_VAR(vString, Value, "");

protected:
  void declareVars(CsvBuilder &b) override {
    b.var(Value);
    ToggleRowTemplate::declareVars(b);
  }

  AnimeMessage rowLabel() const override {
    AnimeMessage m = ToggleRowTemplate::rowLabel();
    m.offsetX = kLabelX;
    m.offsetY = kLabelY;
    m.fontW = kLabelFontW;
    m.fontH = kLabelFontH;
    m.priorityExpr = "pos.pri-0.5";
    return m;
  }

  void buildValue(CsvBuilder &b) override {
    AnimeMessage m = rowLabel();
    m.offsetX = kRowW - kValueInset;
    m.offsetY = kValueY;
    m.fontW = kValueFont;
    m.fontH = kValueFont;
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
                       kFooterAIconX,
                       kFooterALabelX},
                      {{BD_UV_VAR("FtrBUv"), Action::Cancel},
                       "FtrB",
                       kFooterBIconX,
                       kFooterBLabelX}},
                     {kFooterIconY, kFooterIconSize, kFooterLabelY,
                      kFooterFontW, kFooterFontH}};

  MenuOrg list{.name = kMenuName,
               .x = kListX,
               .y = kListY,
               .w = kRowW,
               .h = (int(ListMenu::kWindowRows) - 1) * kRowStride + kRowH,
               .priority = 3,
               .startCurX = kListX - 5,
               .startCurY = kListY + kRowH / 2,
               .curDir = "RIGHT",
               .itemW = kRowW,
               .itemH = kRowH,
               .itemAlpha = 128,
               .itemOnType = "BTN01_ON",
               .itemOffType = "BTN01_OF",
               .rows = int(ListMenu::kWindowRows),
               .cols = 1,
               .defaultItem = 0,
               .templateCSV = kRowCSV};

  void build(CsvBuilder &b) override {
    const auto desc = [](int y, const char *var) {
      return AnimeMessageAbs{.frameStart = "start",
                             .x = kDescLineX,
                             .y = y,
                             .fontW = kDescFontW,
                             .fontH = kDescFontH,
                             .priority = 1,
                             .contentVar = var};
    };

    b.comment("variable definitions").vars(start, alpha);
    b.vars(Title, Desc0, Desc1);
    footer.DeclareVars(b);
    b.blank();

    b.comment("panel behind the whole screen").comment(kColsWindow);
    b.window(WndOrg{.frameStart = "start",
                    .x = kPanelX,
                    .y = kPanelY,
                    .w = kPanelW,
                    .h = kPanelH,
                    .priority = 5,
                    .wndTypeVar = nullptr,
                    .wndTypeLiteral = "BTN01_OF",
                    .alpha = 200,
                    .r = 30,
                    .g = 50,
                    .b = 120});
    b.blank().comment("description box");
    b.window(WndOrg{.frameStart = "start",
                    .x = kDescX,
                    .y = kDescY,
                    .w = kDescW,
                    .h = kDescH,
                    .priority = 2,
                    .wndTypeVar = nullptr,
                    .wndTypeLiteral = "BTN01_OF",
                    .alpha = 125});
    b.blank().comment("thin rule under the title").comment(kColsFrame);
    b.frame(AnimeFrame{.frameStart = "start",
                       .x = kRuleX,
                       .y = kRuleY,
                       .w = kRuleW,
                       .h = 2,
                       .priority = 4,
                       .alphaRef = "alpha-127"});
    b.blank();

    b.comment("list").comment(kColsMenu).menu(list).blank();

    b.comment(kColsMessage)
        .message(AnimeMessageAbs{.frameStart = "start",
                                 .x = kTitleX,
                                 .y = kTitleY,
                                 .fontW = 43,
                                 .fontH = 48,
                                 .priority = 0,
                                 .contentVar = Title.name()})
        .message(desc(kDescLine0Y, Desc0.name()))
        .message(desc(kDescLine1Y, Desc1.name()))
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
  i18n::SyncLocale();
  confirm_ = clean(spec_.confirm);
  cancel_ = clean(spec_.cancel);
  confirmDefault_ = spec_.confirm.empty() ? i18n::Text("footer.select")
                                          : std::string();
  cancelDefault_ =
      spec_.cancel.empty() ? i18n::Text("footer.back") : std::string();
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
      text, kDescFontW, f32(kDescW - 2 * (kDescLineX - kDescX)), 2);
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
