/**
 * @file    engine/menus/list_menu.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/menus/list_menu.h"

#include <algorithm>
#include <iterator>
#include <string_view>

#include "core/i18n.h"
#include "core/logging.h"
#include "engine/glyph_set.h"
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

constexpr u32 kNoGeneration = 0xFFFFFFFFu;

constexpr PromptGlyph kFooterGlyphs[] = {
    {"FtrAUv", {"FtrAUv.x", "FtrAUv.y", "FtrAUv.w", "FtrAUv.h"},
     Action::Confirm},
    {"FtrBUv", {"FtrBUv.x", "FtrBUv.y", "FtrBUv.w", "FtrBUv.h"},
     Action::Cancel},
};

// The camp item list row (L_itm_itmbtn.csv) without its icon: the window the
// engine drives through WndType, the name, and a count column in the number
// font that the shop price column also uses.
class ListRowTemplate final : public ToggleRowTemplate {
public:
  ListRowTemplate()
      : ToggleRowTemplate(kListX, kListY, kRowW, kRowH, kRowPri) {
    wndType.set("BTN01_OF");
  }

  StringV value{"Value", ""};

protected:
  void declareVars(CsvBuilder &b) override {
    b.var(value);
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
    m.contentVar = value.name();
    m.font = "highway";
    m.posType = "right";
    b.comment(kColsMessage).message(m);
  }
};

class ListLayout final : public AnimeLayout {
public:
  FloatV start{"start", 1.0};
  FloatV alpha{"alpha", 255.0};
  StringV title{"Title", ""};
  StringV desc0{"Desc0", ""};
  StringV desc1{"Desc1", ""};
  StringV ftrA{"FtrA", ""};
  StringV ftrB{"FtrB", ""};

  AnimeMenuWidget list{.name = kMenuName,
                       .x = kListX,
                       .y = kListY,
                       .w = kRowW,
                       .h = 0,
                       .priority = 3,
                       .startCurX = kListX - 5,
                       .startCurY = kListY + kRowH / 2,
                       .curDir = "RIGHT",
                       .itemW = kRowW,
                       .itemH = kRowH,
                       .itemAlpha = 128,
                       .itemOnType = "BTN01_ON",
                       .itemOffType = "BTN01_OF",
                       .rows = 0,
                       .cols = 1,
                       .defaultItem = 0,
                       .templateCSV = kRowCSV};

  // The engine strides the rows by (h - itemH) / (rows - 1), so this keeps the
  // stock 45px stride however many rows there are. defaultItem stays 0 so the
  // engine creates no entries of its own.
  void SetRowCount(size_t count) {
    const int rows = static_cast<int>(std::min(count, ListMenu::kWindowRows));
    list.rows = rows;
    list.h = (rows - 1) * kRowStride + kRowH;
    list.defaultItem = 0;
  }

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
    b.var(title).var(desc0).var(desc1).var(ftrA).var(ftrB);
    b.blank();

    b.comment("panel behind the whole screen").comment(kColsWindow);
    b.window(AnimeWindow{.frameStart = "start",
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
    b.window(AnimeWindow{.frameStart = "start",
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
                                 .contentVar = title.name()})
        .message(desc(kDescLine0Y, desc0.name()))
        .message(desc(kDescLine1Y, desc1.name()))
        .blank();

    b.comment("footer cap rects, written by ListMenu");
    for (const PromptGlyph &g : kFooterGlyphs) {
      b.pos(AnimePos{g.posVar, 0, 0, 0, 0});
      Glyphs::DeclareChordCap(b, g.posVar);
    }

    const struct {
      int iconX, labelX;
      const char *label;
    } kFooter[] = {{kFooterAIconX, kFooterALabelX, ftrA.name()},
                   {kFooterBIconX, kFooterBLabelX, ftrB.name()}};
    static_assert(std::size(kFooter) == std::size(kFooterGlyphs));

    b.blank().comment("footer button icons").comment(kColsTex);
    for (size_t i = 0; i < std::size(kFooter); ++i)
      Glyphs::EmitChordCap(b,
                           AnimeTexAbs{.frameStart = "start",
                                       .x = kFooter[i].iconX,
                                       .y = kFooterIconY,
                                       .w = kFooterIconSize,
                                       .h = kFooterIconSize,
                                       .priority = 0,
                                       .alpha = 255,
                                       .uv = {},
                                       .file = kHelpSheetTex,
                                       .helpUv = &kFooterGlyphs[i].uv},
                           kFooterGlyphs[i].posVar);
    b.blank().comment("footer labels").comment(kColsMessage);
    for (const auto &f : kFooter)
      b.message(AnimeMessageAbs{.frameStart = "start",
                                .x = f.labelX,
                                .y = kFooterLabelY,
                                .fontW = kFooterFontW,
                                .fontH = kFooterFontH,
                                .contentVar = f.label,
                                .ruby = true});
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
// The providers run per read, so each Open still sees the row count it set.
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
    state_ = State::Cancelled;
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
  loadFrames_ = 0;
  frames_ = 0;
  shown_ = -1;
  ready_ = false;
  glyphGeneration_ = kNoGeneration;
  cursor_.Reset();

  RegisterVFS();
  ListScreen().SetRowCount(count);
  const std::string csv = std::string(kCSVDir) + kListCSV;
  task_ = D2AnimeTask::Load(parent, csv.c_str(), D2AnimeTask::Reveal::Held);
  if (!task_) {
    REXBD_WARN("list screen did not load");
    state_ = State::Cancelled;
    return;
  }
  state_ = State::Open;
}

void ListMenu::Close() {
  task_.Kill();
  task_ = D2AnimeTask();
  menu_ = AnimeMenu();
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
  state_ = State::Idle;
  ready_ = false;
}

void ListMenu::Reset() {
  task_ = D2AnimeTask();
  menu_ = AnimeMenu();
  cursor_.Reset();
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
  state_ = State::Idle;
  ready_ = false;
  picked_ = -1;
  loadFrames_ = 0;
  frames_ = 0;
  glyphGeneration_ = 0;
  shown_ = -1;
  released_ = false;
}

ListMenu::State ListMenu::Finish(State result) {
  state_ = result;
  return state_;
}

ListMenu::State ListMenu::Update() {
  if (state_ != State::Open)
    return state_;
  if (!task_) {
    REXBD_WARN("list screen is gone, closing the list");
    return Finish(State::Cancelled);
  }
  if (!ready_ && !Prepare())
    return state_;
  if (!menu_) {
    REXBD_WARN("list menu is gone, closing the list");
    return Finish(State::Cancelled);
  }
  Run();
  return state_;
}

bool ListMenu::Prepare() {
  if (++loadFrames_ > kLoadFrameLimit) {
    REXBD_WARN("list screen did not finish loading, closing the list");
    Finish(State::Cancelled);
    return false;
  }
  if (!task_.IsReady())
    return false;
  menu_ = task_.FindMenu(kMenuName);
  if (!menu_)
    return false;

  const int count = static_cast<int>(spec_.rows.size());
  for (int i = 0; i < count; ++i)
    menu_.AddEntryData(i, spec_.rows[i].enabled);

  task_.SetVisibleAndPlay(true);
  menu_.SetVisibleAndPlay(true);
  menu_.SetActive(true);
  menu_.AttachCursor();

  if (spec_.start > 0 && spec_.start < count) {
    const int rows = static_cast<int>(kWindowRows);
    menu_.SetScrollOffset(
        static_cast<u16>(std::max(0, std::min(spec_.start, count - rows))));
    menu_.SetCursorIndex(spec_.start);
  }

  ready_ = true;
  released_ = false;
  frames_ = 0;
  return true;
}

void ListMenu::WriteFooterCaps() {
  const u32 generation = Glyphs::Get().Generation();
  if (generation == glyphGeneration_)
    return;
  glyphGeneration_ = generation;
  for (const PromptGlyph &g : kFooterGlyphs)
    Glyphs::Get().PushChordCap(task_, g.posVar, g.uv, g.action);
}

void ListMenu::WriteRows() {
  const size_t count = spec_.rows.size();
  const u32 enabledColor = menu_.EnableColor();
  const u32 disabledColor = menu_.DisableColor();
  menu_.ForEachRow(count, [&](int slot, int index, AnimeData bag) {
    bag.SetTextU16("Name", labels_[index]);
    bag.SetTextU16("Value", values_[index]);
    const bool enabled = spec_.rows[index].enabled;
    menu_.SetToggleRow(slot, bag, enabled, enabled ? enabledColor : disabledColor);
  });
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
  WriteFooterCaps();
  menu_.SetActive(true);

  const int count = static_cast<int>(spec_.rows.size());
  cursor_.Poll(menu_, spec_.rows.size(), [&](int index) { Describe(index); });

  AnimeData bag = task_.AnimeData();
  bag.SetTextU16("Title", title_);
  if (confirmDefault_.empty())
    bag.SetTextU16("FtrA", confirm_);
  else
    bag.SetText("FtrA", confirmDefault_);
  if (cancelDefault_.empty())
    bag.SetTextU16("FtrB", cancel_);
  else
    bag.SetText("FtrB", cancelDefault_);
  const Lines blank{};
  const Lines &lines = shown_ >= 0 && shown_ < count ? descriptions_[shown_] : blank;
  bag.SetTextU16("Desc0", lines[0]);
  bag.SetTextU16("Desc1", lines[1]);
  WriteRows();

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
  const int index = menu_.CursorIndex();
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
