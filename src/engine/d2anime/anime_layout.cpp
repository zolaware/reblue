/**
 * @file    engine/d2anime/anime_layout.cpp
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 * @license     BSD 3-Clause - see LICENSE
 */
#include "engine/d2anime/anime_layout.h"
#include "engine/d2anime/anime_data.h"

#include <format>
#include <string>
#include <string_view>

#include <rex/types.h>

namespace bd::engine {

namespace {

// The 'type,frame start,frame interval' prefix every element row carries. A
// To row drops the timing columns and names no type, so the engine reads it as
// the destination of the segment above it.
std::string KeyHead(CsvBuilder::Key k, const char *type, const char *frameStart,
                    int frameInterval) {
  switch (k) {
  case CsvBuilder::Key::Hold:
    return std::format("{}+,{},{}", type, frameStart, frameInterval);
  case CsvBuilder::Key::To:
    return "-,,";
  default:
    return std::format("{},{},{}", type, frameStart, frameInterval);
  }
}

constexpr ColorFields kRowColor = BD_VAR_COLOR("Color");

} // namespace

std::string AnimeExpr::Offset(std::string_view var, int offset) {
  return std::format("{}+{}", var, offset);
}

void CsvBuilder::line(const std::string &content) {
  csv_ += content;
  int commas = 0;
  for (char c : content)
    if (c == ',')
      ++commas;
  for (int i = commas; i < 18; ++i)
    csv_ += ',';
  csv_ += "\r\n";
}

CsvBuilder &CsvBuilder::panel(const D2AniOrg &p) {
  line(std::format("d2anime,{},{},{},{},{}", p.frameStart, p.frameInterval,
                   p.name, p.csvFile, p.loop));
  return *this;
}

CsvBuilder &CsvBuilder::var(const vFloat &v) {
  line(std::format("float,{},{}", v.name(), v.value()));
  return *this;
}

CsvBuilder &CsvBuilder::var(const vString &v) {
  line(std::format("string,{},{}", v.name(), v.value()));
  return *this;
}

CsvBuilder &CsvBuilder::var(const vColor &v) {
  auto c = v.value();
  // Engine parser order: color,name,alpha,red,green,blue
  line(std::format("color,{},{},{},{},{}", v.name(), c.a, c.r, c.g, c.b));
  return *this;
}

CsvBuilder &CsvBuilder::pos(const vPos &p) {
  if (p.hasPri)
    line(std::format("pos,{},{},{},{},{},{}", p.name, p.x, p.y, p.w, p.h,
                     p.pri));
  else
    line(std::format("pos,{},{},{},{},{}", p.name, p.x, p.y, p.w, p.h));
  return *this;
}

CsvBuilder &CsvBuilder::window(const WndOrg &w, Key k) {
  std::string alpha = w.alphaExpr.Or(w.alpha);
  if (w.posRef) {
    const char *wndType = w.wndTypeVar ? w.wndTypeVar : w.wndTypeLiteral;
    std::string xf = w.offsetX ? std::format("{}.x+{}", w.posRef, w.offsetX)
                               : std::format("{}.x", w.posRef);
    std::string yf = w.offsetY ? std::format("{}.y+{}", w.posRef, w.offsetY)
                               : std::format("{}.y", w.posRef);
    std::string wf = w.relWExpr ? std::string(w.relWExpr.c_str())
                     : w.relW   ? std::format("{}", w.relW)
                                : std::format("{}.w", w.posRef);
    std::string hf =
        w.relH ? std::format("{}", w.relH) : std::format("{}.h", w.posRef);
    line(std::format("{},{},{},{},{},{}.pri,{},{},{},{},{}",
                     KeyHead(k, "window", w.frameStart, w.frameInterval), xf,
                     yf, wf, hf, w.posRef, wndType, alpha, w.r, w.g, w.b));
  } else {
    const char *wndType =
        w.wndTypeVar ? w.wndTypeVar
                     : (w.wndTypeLiteral ? w.wndTypeLiteral : kWndBtnOff);
    std::string yf = w.yExpr.Or(w.y);
    line(std::format("{},{},{},{},{},{},{},{},{},{},{}",
                     KeyHead(k, "window", w.frameStart, w.frameInterval), w.x,
                     yf, w.w, w.h, w.priority, wndType, alpha, w.r, w.g, w.b));
  }
  return *this;
}

CsvBuilder &CsvBuilder::message(const MsgOrg &m, Key k) {
  const std::string xf =
      m.posRef ? std::format("{}.x+{}", m.posRef, m.offsetX) : m.xExpr.Or(m.x);
  const std::string yf =
      m.posRef ? std::format("{}.y+{}", m.posRef, m.offsetY) : m.yExpr.Or(m.y);
  const std::string fontW = m.fontWExpr.Or(m.fontW);
  const std::string pri = m.priorityExpr.Or(m.priority);
  std::string alpha = m.alphaExpr.Or(m.alpha);
  std::string r = m.rExpr.Or(m.r);
  std::string g = m.gExpr.Or(m.g);
  std::string bl = m.bExpr.Or(m.b);
  if (m.colorVar) {
    alpha = std::format("{}.a", m.colorVar);
    r = std::format("{}.r", m.colorVar);
    g = std::format("{}.g", m.colorVar);
    bl = std::format("{}.b", m.colorVar);
  }
  std::string row =
      std::format("{},{},{},{},{},{},{},{},{},{},{}",
                  KeyHead(k, "message", m.frameStart, m.frameInterval), xf, yf,
                  fontW, m.fontH, pri, alpha, r, g, bl, m.contentVar);
  // Column 13 is the font name, 14 the alignment, then LineCnt, OffSetY, Ruby.
  if (m.posType || m.font || m.ruby) {
    row += ',';
    row += m.font ? m.font : "";
    row += ',';
    row += m.posType ? m.posType : "";
  }
  if (m.ruby)
    row += ",0,0,TRUE";
  line(row);
  return *this;
}

CsvBuilder &CsvBuilder::tex(const TexOrg &t, Key k) {
  const std::string xf =
      t.posRef ? std::format("{}.x+{}", t.posRef, t.offsetX) : t.xExpr.Or(t.x);
  const std::string yf =
      t.posRef ? std::format("{}.y+{}", t.posRef, t.offsetY) : t.yExpr.Or(t.y);
  const std::string wf = t.wExpr.Or(t.w);
  const std::string u0f =
      t.helpUv ? std::string(t.helpUv->u0) : t.u0Expr.Or(t.uv.u0);
  const std::string v0f =
      t.helpUv ? std::string(t.helpUv->v0) : t.v0Expr.Or(t.uv.v0);
  const std::string u1f =
      t.helpUv ? std::string(t.helpUv->u1) : t.u1Expr.Or(t.uv.u1);
  const std::string v1f =
      t.helpUv ? std::string(t.helpUv->v1) : t.v1Expr.Or(t.uv.v1);
  const std::string pri = t.priorityExpr.Or(t.priority);
  const std::string alpha = t.alphaExpr.Or(t.alpha);
  std::string row =
      std::format("{},{},{},{},{},{},{},{},{},{},{},{}",
                  KeyHead(k, "tex", t.frameStart, t.frameInterval), xf, yf, wf,
                  t.h, pri, alpha, u0f, v0f, u1f, v1f, t.file);
  if (t.tag) {
    row += ',';
    row += t.tag;
  }
  line(row);
  return *this;
}

CsvBuilder &CsvBuilder::frame(const FrameOrg &f, Key k) {
  const std::string xf = f.posRef ? std::format("{}.x+{}", f.posRef, f.offsetX)
                                  : std::format("{}", f.x);
  const std::string yf =
      f.posRef ? std::format("{}.y+{}", f.posRef, f.offsetY) : f.yExpr.Or(f.y);
  const std::string wf = f.wExpr.Or(f.w);
  const std::string pri = f.priorityExpr.Or(f.priority);
  std::string row =
      std::format("{},{},{},{},{},{},{},{},{},{}",
                  KeyHead(k, "frame", f.frameStart, f.frameInterval), xf, yf,
                  wf, f.h, pri, f.alphaRef, f.r, f.g, f.b);
  if (f.tag) {
    row += ',';
    row += f.tag;
  }
  line(row);
  return *this;
}

CsvBuilder &CsvBuilder::transition(const TransOrg &t) {
  line(std::format("trans,{},{},{},{},{},{},{}", t.frameStart, t.frameInterval,
                   t.kind, t.var, t.from, t.to, t.enable));
  return *this;
}

CsvBuilder &CsvBuilder::menu(const MenuOrg &m) {
  line(std::format("menu,{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{}",
                   m.x, m.y, m.w, m.h, m.priority, m.name, m.startCurX,
                   m.startCurY, m.curDir, m.itemW, m.itemH, m.itemAlpha,
                   m.itemOnType, m.itemOffType, m.rows, m.cols, m.defaultItem,
                   m.templateCSV));
  return *this;
}

CsvBuilder &CsvBuilder::menuSet(const MenuOrg &m, int index,
                                const char *varName, const char *value) {
  return menuSet(m.name, index, varName, value);
}

CsvBuilder &CsvBuilder::menuSet(const char *menuName, int index,
                                const char *varName, const char *value) {
  line(std::format("menu_set,{},{},{},{}", menuName, index, varName, value));
  return *this;
}

CsvBuilder &CsvBuilder::set(const D2AniOrg &p, const char *varName,
                            const char *value) {
  line(std::format("set,{}.{},{}", p.name, varName, value));
  return *this;
}

CsvBuilder &CsvBuilder::set(const std::string &target,
                            const std::string &value) {
  line(std::format("set,{},{}", target, value));
  return *this;
}

CsvBuilder &CsvBuilder::setVal(const std::string &target, double value) {
  line(std::format("setval,{},{}", target, value));
  return *this;
}

CsvBuilder &CsvBuilder::setVal(const std::string &target,
                               const std::string &values) {
  line(std::format("setval,{},{}", target, values));
  return *this;
}

CsvBuilder &CsvBuilder::comment(const char *text) {
  line(std::format("#{}", text));
  return *this;
}

CsvBuilder &CsvBuilder::comment(const std::string &text) {
  line(std::format("#{}", text));
  return *this;
}

CsvBuilder &CsvBuilder::blank() {
  csv_ += "\r\n";
  return *this;
}

MsgOrg AnimeLayout::DescLine(int x, int y, const char *var) {
  return MsgOrg{.frameStart = "start",
                .x = x,
                .y = y,
                .fontW = kDescLine.fontW,
                .fontH = kDescLine.fontH,
                .priority = kDescLine.priority,
                .alpha = kDescLine.alpha,
                .r = kDescLine.gray,
                .g = kDescLine.gray,
                .b = kDescLine.gray,
                .contentVar = var};
}

std::string AnimeLayout::ToCSV() {
  vars_.clear();
  CsvBuilder b;
  build(b);
  return b.build();
}

void AnimeLayout::SyncVars(AnimeData varBag) {
  for (auto &ref : vars_) {
    std::visit(
        [&](auto *var) {
          using T = std::remove_pointer_t<decltype(var)>;
          if constexpr (std::is_same_v<T, vFloat>) {
            varBag.SetFloat(var->name(), var->value());
          } else if constexpr (std::is_same_v<T, vString>) {
            varBag.SetText(var->name(), var->value());
          } else if constexpr (std::is_same_v<T, vColor>) {
            varBag.SetColor(var->name(), var->argb());
          }
        },
        ref);
  }
}

WndOrg RowTemplate::rowWindow() const {
  return {.frameStart = "start",
          .posRef = "pos",
          .wndTypeVar = "WndType",
          .alpha = 128};
}

MsgOrg RowTemplate::rowLabel() const {
  constexpr int kInset = 20;
  MsgOrg m{.frameStart = "start",
           .posRef = "pos",
           .offsetX = kInset,
           .contentVar = "Name",
           .alphaExpr = "alpha"};
  m.offsetY = CenterY(m.fontH);
  return m;
}

void RowTemplate::build(CsvBuilder &b) {
  b.comment("variable definitions").vars(start, alpha).blank().vars(name,
                                                                    wndType);
  declareVars(b);
  b.blank().comment(kColsPos).pos(pos_).blank();

  if (hasWindow())
    b.comment(kColsWindow).window(rowWindow()).blank();

  b.comment(kColsMessage).message(rowLabel()).blank();
  buildValue(b);
}

void ToggleRowTemplate::declareVars(CsvBuilder &b) {
  b.vars(chkOn, chkOff, color, enableColor, disableColor);
}

MsgOrg ToggleRowTemplate::rowLabel() const {
  MsgOrg m = RowTemplate::rowLabel();
  m.alphaExpr = AnimeExpr(kRowColor.a);
  m.rExpr = AnimeExpr(kRowColor.r);
  m.gExpr = AnimeExpr(kRowColor.g);
  m.bExpr = AnimeExpr(kRowColor.b);
  return m;
}

} // namespace bd::engine
