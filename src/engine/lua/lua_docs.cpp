/**
 * @file    engine/lua/lua_docs.cpp
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#include "engine/lua/lua_docs.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/bit.h>
#include <rex/platform/file.h>
#include <rex/string/text.h>

#include "core/logging.h"
#include "engine/lua/lua_events.h"
#include "engine/lua/lua_mirror.h"
#include "engine/lua/lua_mod.h"
#include "engine/lua/lua_mods.h"
#include "engine/lua/lua_state.h"
#include "engine/mirror.h"

namespace bd::engine {

namespace {

struct ClassBase {
  std::string_view name;
  std::string_view base;
};

constexpr std::array<ClassBase, 2> kClassBases{{
    {"Member", "Chara"},
    {"Enemy", "Chara"},
}};

struct CalloutLabel {
  LuaCallout flag;
  std::string_view label;
};

constexpr std::array<CalloutLabel, 4> kCalloutLabels{{
    {LuaCallout::kInfo, "Info"},
    {LuaCallout::kWarning, "Warning"},
    {LuaCallout::kDeprecated, "Deprecated"},
    {LuaCallout::kInternal, "Internal"},
}};

constexpr std::string_view kHookLibrary = "hook";
constexpr std::string_view kHookAddName = "Add";
constexpr std::string_view kHookIDArg = "id";
constexpr std::string_view kHookNameArg = "name";
constexpr std::string_view kHookNameType = "HookName";

constexpr std::string_view kNotepadEnvironment =
    "<Environment ignoreCase=\"yes\" startFunc=\"(\" stopFunc=\")\" "
    "paramSeparator=\",\" terminal=\";\" additionalWordChar=\".:\" />";
// Notepad++ finds a user language's autocomplete file by the language name.
constexpr std::string_view kNotepadLanguage = "lua.reblue";
constexpr std::string_view kNotepadAutoCompletePath = "lua.reblue.xml";
constexpr std::string_view kNotepadLanguagePath = "lua.reblue.udl.xml";
constexpr std::string_view kNotepadBackground = "1E1E1E";
constexpr std::string_view kLuaReservedWords =
    "and break do else elseif end false for function goto if in local nil not "
    "or repeat return then true until while";
constexpr std::string_view kLuaStandardGlobals =
    "assert collectgarbage error getmetatable ipairs load next pairs pcall "
    "print rawequal rawget rawlen rawset require select setmetatable tonumber "
    "tostring type xpcall _G _VERSION string table math utf8 coroutine os io";
constexpr std::string_view kNotepadDelimiters =
    R"(00" 01\ 02" 03' 04\ 05' 06[[ 07 08]] 09 10 11 12 13 14 15 16 17 18 19 20 21 22 23)";
constexpr std::string_view kDBTable = "db";
constexpr std::string_view kGlobalTable = "_G";
constexpr std::string_view kLuaRCPath = ".luarc.json";
constexpr std::string_view kLuaRuntime =
    "Lua " LUA_VERSION_MAJOR "." LUA_VERSION_MINOR;

// fontStyle is 0 for plain, 1 for bold and 2 for italic. colorStyle 1 applies
// fgColor and 0 applies neither color.
struct NotepadStyle {
  std::string_view name;
  std::string_view color;
  u32 fontStyle = 0;
  u32 colorStyle = 1;
};

constexpr std::array<NotepadStyle, 24> kNotepadStyles{{
    {"DEFAULT", "DCDCDC", 0, 0},
    {"COMMENTS", "6A9955", 2},
    {"LINE COMMENTS", "6A9955", 2},
    {"NUMBERS", "B5CEA8", 0},
    {"KEYWORDS1", "C586C0", 1},
    {"KEYWORDS2", "DCDCAA", 0},
    {"KEYWORDS3", "4EC9B0", 1},
    {"KEYWORDS4", "4FC1FF", 0},
    {"KEYWORDS5", "DCDCDC", 0},
    {"KEYWORDS6", "DCDCDC", 0},
    {"KEYWORDS7", "DCDCDC", 0},
    {"KEYWORDS8", "DCDCDC", 0},
    {"OPERATORS", "D4D4D4", 0},
    {"FOLDER IN CODE1", "C586C0", 1},
    {"FOLDER IN CODE2", "DCDCDC", 0},
    {"FOLDER IN COMMENT", "6A9955", 0},
    {"DELIMITERS1", "CE9178", 0},
    {"DELIMITERS2", "CE9178", 0},
    {"DELIMITERS3", "CE9178", 0},
    {"DELIMITERS4", "DCDCDC", 0},
    {"DELIMITERS5", "DCDCDC", 0},
    {"DELIMITERS6", "DCDCDC", 0},
    {"DELIMITERS7", "DCDCDC", 0},
    {"DELIMITERS8", "DCDCDC", 0},
}};

std::string Text(const char *text) { return text ? text : std::string(); }

std::string OneLine(std::string text) {
  std::replace(text.begin(), text.end(), '\n', ' ');
  return text;
}

std::string SetType(const EnumSet &set) {
  std::string prefix = set.Prefix();
  prefix.pop_back();
  return prefix;
}

LuaDocValue ValueOf(const LuaField &field) {
  LuaDocValue v;
  v.name = field.name;
  v.table = field.table;
  v.requiredText = Text(field.requiredText);
  v.required = field.required && v.requiredText.empty();
  v.text = Text(field.text);
  if (field.set)
    v.set = field.set->name;
  const std::string prefix = field.set ? field.set->Prefix() : std::string();
  const std::string luaSet = field.set ? SetType(*field.set) : std::string();
  switch (field.type) {
  case FieldType::kText:
    v.type = v.luaType = "string";
    break;
  case FieldType::kWhole:
    v.type = v.luaType = "integer";
    break;
  case FieldType::kNumber:
    v.type = v.luaType = "number";
    break;
  case FieldType::kMember:
    v.type = field.set ? prefix + " member" : "integer";
    v.luaType = field.set ? luaSet : "integer";
    if (field.set && field.wholeAllowed) {
      v.type += " or integer";
      v.luaType += "|integer";
    }
    break;
  case FieldType::kMembers:
    v.type = field.set ? "list of " + prefix + " members" : "list of integers";
    v.luaType = (field.set ? luaSet : "integer") + "[]";
    if (field.wholeAllowed) {
      v.type += " or integer";
      v.luaType += "|integer";
    }
    break;
  case FieldType::kList: {
    std::string element = "any";
    std::string elementLua = "any";
    if (!field.table.empty()) {
      element = elementLua = std::string(field.table);
    } else if (field.fields) {
      const std::span<const LuaField> fields = field.fields();
      if (fields.size() == 1) {
        const LuaDocValue inner = ValueOf(fields[0]);
        element = inner.type;
        elementLua = inner.luaType.find('|') == std::string::npos
                         ? inner.luaType
                         : "(" + inner.luaType + ")";
        if (v.set.empty())
          v.set = inner.set;
      }
    }
    v.type = "list of " + element;
    v.luaType = elementLua + "[]";
    break;
  }
  case FieldType::kBlock:
    v.type = v.luaType = field.table.empty() ? "table" : std::string(field.table);
    break;
  case FieldType::kRow: {
    const std::string rows =
        field.rows ? std::format("db.{} row", field.rows->Lua()) : "db row";
    v.type = (field.set ? prefix + " member, " : std::string()) + rows +
             " or integer";
    v.luaType = (field.set ? luaSet + "|" : std::string()) + "DBRow|integer";
    break;
  }
  case FieldType::kFunction:
    v.type = v.luaType = "function";
    if (field.typeText)
      v.type = field.typeText;
    if (field.luaType)
      v.luaType = field.luaType;
    break;
  case FieldType::kAny:
    v.type = v.luaType = field.table.empty() ? "any" : std::string(field.table);
    if (field.typeText)
      v.type = field.typeText;
    if (field.luaType)
      v.luaType = field.luaType;
    break;
  }
  if (!field.fallback.empty()) {
    const bool word = std::isalpha(static_cast<unsigned char>(field.fallback[0]));
    v.fallback = field.set && word ? field.set->Constant(field.fallback)
                                   : std::string(field.fallback);
  }
  return v;
}

LuaDocValue ReturnOf(const char *type, const char *text,
                     std::string_view table) {
  LuaDocValue v;
  v.type = Text(type);
  if (v.type.ends_with('?')) {
    v.type.pop_back();
    v.nilable = true;
  }
  v.table = table;
  if (!v.table.empty() && v.type == "table")
    v.type = v.table;
  v.luaType = v.type;
  v.text = Text(text);
  return v;
}

LuaDocFunction FunctionOf(const LuaFunction &function) {
  LuaDocFunction out;
  out.owner = function.owner;
  out.name = function.name;
  out.call = function.Call();
  out.method = function.kind == LuaKind::kMethod;
  for (const LuaField &arg : function.args)
    out.args.push_back(ValueOf(arg));
  if (out.owner == kHookLibrary)
    for (LuaDocValue &arg : out.args)
      if (arg.name == kHookNameArg)
        arg.luaType = kHookNameType;
  for (const LuaReturn &ret : function.returns)
    out.returns.push_back(ReturnOf(ret.type, ret.text, ret.table));
  out.text = Text(function.text);
  for (const CalloutLabel &callout : kCalloutLabels)
    if (rex::HasFlags(function.callouts, callout.flag))
      out.callouts.emplace_back(callout.label);
  out.calloutText = Text(function.calloutText);
  out.added = Text(function.added);
  return out;
}

void AddRowFields(std::vector<LuaDocValue> &out, const MirrorType &type,
                  const std::string &prefix) {
  for (const MirrorField &field : type.fields) {
    LuaDocValue v;
    v.name = prefix + std::string(field.lua);
    std::string element;
    std::string elementLua;
    if (field.kind == MirrorKind::kStruct) {
      element = elementLua = "table";
    } else if (MirrorCollection::IsText(field.kind) ||
               field.kind == MirrorKind::kLabel) {
      element = elementLua = "string";
    } else if (field.kind == MirrorKind::kF32) {
      element = elementLua = "number";
    } else {
      element = elementLua = "integer";
    }
    if (field.set) {
      v.set = field.set->name;
      element += ", a " + field.set->Prefix() + " value";
    }
    if (field.count > 1) {
      v.type = "list of " + element;
      v.luaType = elementLua + "[]";
      v.text = std::format("Holds {} entries.", field.count);
    } else {
      v.type = element;
      v.luaType = elementLua;
    }
    out.push_back(std::move(v));
    if (field.element) {
      AddRowFields(out, *field.element,
                   prefix + std::string(field.lua) +
                       (field.count > 1 ? "[]." : "."));
    }
  }
}

std::string ReplaceAll(std::string text, std::string_view from,
                       std::string_view to) {
  size_t at = 0;
  while ((at = text.find(from, at)) != std::string::npos) {
    text.replace(at, from.size(), to);
    at += to.size();
  }
  return text;
}

std::string XMLEscape(std::string_view text) {
  std::string out;
  for (const char c : text) {
    switch (c) {
    case '&':
      out += "&amp;";
      break;
    case '<':
      out += "&lt;";
      break;
    case '>':
      out += "&gt;";
      break;
    case '"':
      out += "&quot;";
      break;
    case '\n':
      out += ' ';
      break;
    default:
      out += c;
    }
  }
  return out;
}

constexpr std::string_view kVarargs = "...";

bool Bracketed(const LuaDocValue &arg) {
  return !arg.required && arg.name != kVarargs;
}

std::string Signature(const LuaDocFunction &function) {
  std::string out = function.call + "(";
  for (size_t i = 0; i < function.args.size(); ++i) {
    const LuaDocValue &arg = function.args[i];
    if (i)
      out += ", ";
    out += Bracketed(arg) ? "[" + arg.name + "]" : arg.name;
  }
  return out + ")";
}

std::string LibraryTitle(const LuaDocGroup &library) {
  return library.name.empty() ? "Global functions"
                              : library.name + " library";
}

using Page = LuaDocPage;

std::string PagePath(Page page, std::string_view name) {
  switch (page) {
  case Page::kIndex:
    return "index.md";
  case Page::kLibrary:
    return std::format("libraries/{}.md", name.empty() ? "globals" : name);
  case Page::kClass:
    return std::format("classes/{}.md", name);
  case Page::kStruct:
    return std::format("structs/{}.md", name);
  case Page::kCollection:
    return std::format("db/{}.md", name);
  case Page::kEnum:
    return std::format("enums/{}.md", name);
  case Page::kHooks:
    return "hooks.md";
  }
  return {};
}

using Row = std::vector<std::string>;

class Format {
public:
  virtual ~Format() = default;
  virtual std::string Text(std::string_view text) const = 0;
  virtual std::string Code(std::string_view text) const = 0;
  virtual std::string Bold(std::string_view text) const = 0;
  virtual std::string Link(std::string_view text, Page page,
                           std::string_view name) const = 0;
  virtual void Heading(int level, std::string_view text) = 0;
  virtual void Paragraph(std::string_view text) = 0;
  virtual void CodeBlock(std::string_view code) = 0;
  virtual void List(const std::vector<std::string> &items) = 0;
  virtual void Table(const Row &headers, const std::vector<Row> &rows) = 0;

  std::string out;
};

class MarkdownFormat : public Format {
public:
  explicit MarkdownFormat(std::string root) : root_(std::move(root)) {}

  std::string Text(std::string_view text) const override {
    std::string out;
    size_t at = 0;
    while (at < text.size()) {
      const char c = text[at];
      if (c == ' ' || c == '\n') {
        out += ' ';
        ++at;
        continue;
      }
      size_t end = at;
      while (end < text.size() && text[end] != ' ' && text[end] != '\n')
        ++end;
      const std::string_view token = text.substr(at, end - at);
      const size_t open = token.find('<');
      if (open != std::string_view::npos &&
          token.find('>', open) != std::string_view::npos) {
        out += Code(token);
      } else {
        for (const char t : token) {
          if (t == '|')
            out += "\\|";
          else if (t == '*')
            out += "\\*";
          else
            out += t;
        }
      }
      at = end;
    }
    return out;
  }
  std::string Code(std::string_view text) const override {
    return "`" + ReplaceAll(std::string(text), "|", "\\|") + "`";
  }
  std::string Bold(std::string_view text) const override {
    return "**" + Text(text) + "**";
  }
  std::string Link(std::string_view text, Page page,
                   std::string_view name) const override {
    return std::format("[{}]({}{})", Text(text), root_, PagePath(page, name));
  }
  void Heading(int level, std::string_view text) override {
    out += std::string(static_cast<size_t>(level), '#') + " " + Text(text) +
           "\n\n";
  }
  void Paragraph(std::string_view text) override {
    out += std::string(text) + "\n\n";
  }
  void CodeBlock(std::string_view code) override {
    out += "```lua\n" + std::string(code) + "\n```\n\n";
  }
  void List(const std::vector<std::string> &items) override {
    for (const std::string &item : items)
      out += "- " + item + "\n";
    out += "\n";
  }
  void Table(const Row &headers, const std::vector<Row> &rows) override {
    const auto line = [this](const Row &cells) {
      out += "|";
      for (const std::string &cell : cells)
        out += " " + cell + " |";
      out += "\n";
    };
    line(headers);
    out += "|";
    for (size_t i = 0; i < headers.size(); ++i)
      out += "---|";
    out += "\n";
    for (const Row &row : rows)
      line(row);
    out += "\n";
  }

private:
  std::string root_;
};

class PageWriter {
public:
  explicit PageWriter(const LuaDocs &docs) : docs_(docs) {
    for (const LuaDocStruct &s : docs.structs)
      structs_.insert(s.name);
    for (const LuaDocGroup &c : docs.classes)
      classes_.insert(c.name);
    for (const LuaDocEnum &e : docs.enums)
      prefixes_[e.name] = e.prefix;
  }

  std::string TypeCell(const Format &f, const LuaDocValue &v) const {
    struct Hit {
      size_t at;
      size_t length;
      Page page;
      std::string name;
    };
    std::vector<Hit> hits;
    if (!v.table.empty() && structs_.contains(v.table)) {
      const size_t at = v.type.find(v.table);
      if (at != std::string::npos)
        hits.push_back({at, v.table.size(), Page::kStruct, v.table});
    }
    if (const auto it = prefixes_.find(v.set); it != prefixes_.end()) {
      const size_t at = v.type.find(it->second);
      if (at != std::string::npos)
        hits.push_back({at, it->second.size(), Page::kEnum, v.set});
    }
    if (hits.empty() && classes_.contains(v.type))
      hits.push_back({0, v.type.size(), Page::kClass, v.type});
    if (hits.empty() && structs_.contains(v.type))
      hits.push_back({0, v.type.size(), Page::kStruct, v.type});
    std::sort(hits.begin(), hits.end(),
              [](const Hit &a, const Hit &b) { return a.at < b.at; });
    std::string out;
    size_t at = 0;
    for (const Hit &hit : hits) {
      if (hit.at < at)
        continue;
      out += f.Text(v.type.substr(at, hit.at - at));
      out += f.Link(v.type.substr(hit.at, hit.length), hit.page, hit.name);
      at = hit.at + hit.length;
    }
    return out + f.Text(v.type.substr(at) + (v.nilable ? " or nil" : ""));
  }

  static std::string RequiredCell(const LuaDocValue &v) {
    if (!v.requiredText.empty())
      return v.requiredText;
    return v.required ? "Yes" : "No";
  }

  void Values(Format &f, std::string_view first,
              const std::vector<LuaDocValue> &values) const {
    std::vector<Row> rows;
    for (const LuaDocValue &v : values)
      rows.push_back({f.Code(v.name), TypeCell(f, v), RequiredCell(v),
                      v.fallback.empty() ? std::string() : f.Code(v.fallback),
                      f.Text(v.text)});
    f.Table({std::string(first), "Type", "Required", "Default", "Meaning"},
            rows);
  }

  void Plain(Format &f, std::string_view first,
             const std::vector<LuaDocValue> &values) const {
    std::vector<Row> rows;
    for (const LuaDocValue &v : values)
      rows.push_back({f.Code(v.name), TypeCell(f, v), f.Text(v.text)});
    f.Table({std::string(first), "Type", "Meaning"}, rows);
  }

  void Returns(Format &f, const std::vector<LuaDocValue> &values) const {
    std::vector<Row> rows;
    for (const LuaDocValue &v : values)
      rows.push_back({TypeCell(f, v), f.Text(v.text)});
    f.Table({"Return type", "Meaning"}, rows);
  }

  void Function(Format &f, const LuaDocFunction &function, int level) const {
    f.Heading(level, function.call);
    f.CodeBlock(Signature(function));
    if (!function.text.empty())
      f.Paragraph(f.Text(function.text));
    if (!function.callouts.empty()) {
      std::string label;
      for (const std::string &callout : function.callouts)
        label += (label.empty() ? "" : ", ") + callout;
      f.Paragraph(f.Bold(label + ".") + " " + f.Text(function.calloutText));
    }
    if (!function.added.empty())
      f.Paragraph(f.Text("Added in version " + function.added + "."));
    if (!function.args.empty())
      Values(f, "Argument", function.args);
    if (!function.returns.empty())
      Returns(f, function.returns);
  }

  void Library(Format &f, const LuaDocGroup &library) const {
    f.Heading(1, LibraryTitle(library));
    const bool values = library.name.empty() && !docs_.globals.empty();
    f.Paragraph(f.Text(
        !library.name.empty()
            ? "This page lists the functions of the " + library.name +
                  " library."
            : values ? "This page lists the global values and functions."
                     : "This page lists the global functions."));
    if (values) {
      f.Heading(2, "Values");
      Plain(f, "Value", docs_.globals);
      f.Heading(2, "Functions");
    }
    for (const LuaDocFunction &function : library.functions)
      Function(f, function, values ? 3 : 2);
  }

  void Class(Format &f, const LuaDocGroup &type) const {
    const bool sections = !type.constructors.empty() || !type.fields.empty() ||
                          !type.operators.empty();
    f.Heading(1, type.name);
    f.Paragraph(f.Text(sections ? "This page lists the constructors, fields, "
                                  "operators and methods of " +
                                      type.name + "."
                                : "This page lists the methods of " +
                                      type.name + "."));
    if (!type.base.empty())
      f.Paragraph(f.Text(type.name + " has every method of ") +
                  f.Link(type.base, Page::kClass, type.base) + f.Text("."));
    if (!type.constructors.empty()) {
      f.Heading(2, "Constructors");
      for (const LuaDocFunction &function : type.constructors)
        Function(f, function, 3);
    }
    if (!type.fields.empty()) {
      f.Heading(2, "Fields");
      Plain(f, "Field", type.fields);
    }
    if (!type.operators.empty()) {
      f.Heading(2, "Operators");
      std::vector<Row> rows;
      for (const LuaDocOperator &op : type.operators)
        rows.push_back({f.Code(op.expression), f.Text(op.result),
                        f.Text(op.text)});
      f.Table({"Expression", "Result", "Meaning"}, rows);
    }
    if (sections)
      f.Heading(2, "Methods");
    for (const LuaDocFunction &function : type.functions)
      Function(f, function, sections ? 3 : 2);
  }

  void Struct(Format &f, const LuaDocStruct &s) const {
    f.Heading(1, s.name);
    if (!s.text.empty())
      f.Paragraph(f.Text(s.text));
    if (!s.fields.empty())
      Values(f, "Field", s.fields);
  }

  void Collection(Format &f, const LuaDocCollection &c) const {
    const std::string name = "db." + c.name;
    f.Heading(1, name);
    f.Paragraph(f.Text("This page lists the fields of a " + name +
                       " row and the methods of " + name + "."));
    f.Heading(2, "Row fields");
    Plain(f, "Field", c.fields);
    f.Heading(2, "Methods");
    for (const LuaDocFunction &function : c.methods)
      Function(f, function, 3);
  }

  void Enum(Format &f, const LuaDocEnum &e) const {
    f.Heading(1, e.prefix + " constants");
    f.Paragraph(f.Text("This page lists the " + e.prefix + " constants."));
    if (e.bits)
      f.Paragraph(f.Text("The constants are flag bits. A value can combine "
                         "several of them."));
    if (!e.source.empty())
      f.Paragraph(f.Bold("Name source.") + " " + f.Text(e.source + "."));
    bool texts = false;
    for (const LuaDocMember &m : e.members)
      texts = texts || !m.text.empty();
    std::vector<Row> rows;
    for (const LuaDocMember &m : e.members) {
      Row row{f.Code(m.constant), e.bits ? std::format("0x{:X}", m.value)
                                         : std::to_string(m.value)};
      if (texts)
        row.push_back(f.Text(m.text));
      rows.push_back(std::move(row));
    }
    Row headers{"Constant", "Value"};
    if (texts)
      headers.push_back("Meaning");
    f.Table(headers, rows);
    if (e.uses.empty())
      return;
    f.Heading(2, "Used by");
    std::vector<std::string> items;
    for (const LuaDocUse &use : e.uses)
      items.push_back(f.Link(use.label, use.page, use.name));
    f.List(items);
  }

  void Hooks(Format &f) const {
    f.Heading(1, "Hooks");
    f.Paragraph(f.Text(
        "This page lists every event that hook.Add takes, with the arguments "
        "that its functions receive and the values that they can return. For "
        "an event with return values, the functions after one that returns an "
        "accepted value other than nil do not run. A function that raises an "
        "error or returns a value the event does not accept is removed, and "
        "the error is logged."));
    for (const LuaDocHook &hook : docs_.hooks) {
      f.Heading(2, hook.name);
      if (!hook.text.empty())
        f.Paragraph(f.Text(hook.text));
      if (!hook.args.empty())
        Plain(f, "Argument", hook.args);
      if (!hook.returns.empty())
        Returns(f, hook.returns);
    }
  }

  std::vector<std::pair<std::string, std::vector<std::string>>>
  Sections(const Format &f) const {
    std::vector<std::pair<std::string, std::vector<std::string>>> out;
    std::vector<std::string> items;
    for (const LuaDocGroup &library : docs_.libraries)
      items.push_back(f.Link(library.name.empty() ? "Global functions"
                                                  : library.name,
                             Page::kLibrary, library.name));
    out.emplace_back("Libraries", std::move(items));
    items.clear();
    for (const LuaDocGroup &type : docs_.classes)
      items.push_back(f.Link(type.name, Page::kClass, type.name));
    out.emplace_back("Classes", std::move(items));
    out.emplace_back("Events",
                     std::vector{f.Link("Hooks", Page::kHooks, {})});
    items.clear();
    for (const LuaDocStruct &s : docs_.structs)
      items.push_back(f.Link(s.name, Page::kStruct, s.name));
    out.emplace_back("Table types", std::move(items));
    items.clear();
    for (const LuaDocCollection &c : docs_.collections)
      items.push_back(f.Link("db." + c.name, Page::kCollection, c.name));
    out.emplace_back("db collections", std::move(items));
    items.clear();
    for (const LuaDocEnum &e : docs_.enums)
      items.push_back(f.Link(e.prefix, Page::kEnum, e.name));
    out.emplace_back("Enum sets", std::move(items));
    return out;
  }

private:
  const LuaDocs &docs_;
  std::set<std::string, std::less<>> structs_;
  std::set<std::string, std::less<>> classes_;
  std::map<std::string, std::string, std::less<>> prefixes_;
};

struct XMLKeyword {
  std::string name;
  std::string element;
};

bool IsDocumentedKey(std::string_view key) {
  if (key.empty() || key.starts_with("sol.") || key.starts_with("__"))
    return false;
  for (size_t i = 0; i < key.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(key[i]);
    const bool letter = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                        c == '_';
    if (!letter && !(i > 0 && c >= '0' && c <= '9'))
      return false;
  }
  return true;
}

XMLKeyword StockKeyword(std::string name) {
  std::string element =
      std::format("<KeyWord name=\"{}\" func=\"yes\" />", XMLEscape(name));
  return {std::move(name), std::move(element)};
}

std::vector<XMLKeyword> StockKeywords() {
  sol::state lua;
  LuaMod::OpenSandbox(lua.lua_state());
  std::vector<XMLKeyword> keywords;
  for (const auto &[key, value] : lua.globals()) {
    if (key.get_type() != sol::type::string)
      continue;
    const std::string name = key.as<std::string>();
    if (!IsDocumentedKey(name))
      continue;
    if (value.get_type() == sol::type::function) {
      keywords.push_back(StockKeyword(name));
      continue;
    }
    if (value.get_type() != sol::type::table || name == kGlobalTable)
      continue;
    for (const auto &[member, field] : value.as<sol::table>())
      if (member.get_type() == sol::type::string &&
          field.get_type() == sol::type::function &&
          IsDocumentedKey(member.as<std::string>()))
        keywords.push_back(
            StockKeyword(name + "." + member.as<std::string>()));
  }
  return keywords;
}

constexpr std::array<std::string_view, 5> kPageFolders{
    "classes", "db", "enums", "libraries", "structs"};
constexpr std::string_view kPageExtension = ".md";
constexpr std::array<std::string_view, 2> kRetiredFiles{"reblue.html",
                                                         "lua.xml"};

void RemoveStalePages(const std::filesystem::path &folder,
                      const std::vector<LuaDocFile> &files) {
  std::set<std::string, std::less<>> current;
  for (const LuaDocFile &file : files)
    current.insert(rex::string::utf8_lower_ascii(file.path));
  for (const std::string_view name : kRetiredFiles) {
    std::error_code retired;
    std::filesystem::remove(folder / rex::string::to_path(std::string(name)),
                            retired);
  }
  for (const std::string_view name : kPageFolders) {
    std::error_code ec;
    std::filesystem::directory_iterator it(
        folder / rex::string::to_path(std::string(name)), ec);
    for (; !ec && it != std::filesystem::directory_iterator();
         it.increment(ec)) {
      const std::filesystem::path &path = it->path();
      if (!it->is_regular_file(ec) ||
          rex::string::utf8_lower_ascii(rex::string::PathToUTF8(
              path.extension())) != kPageExtension)
        continue;
      const std::string relative = std::format(
          "{}/{}", name, rex::string::PathToUTF8(path.filename()));
      if (current.contains(rex::string::utf8_lower_ascii(relative)))
        continue;
      std::error_code removed;
      std::filesystem::remove(path, removed);
      if (removed)
        REXBD_ERROR("lua docs could not remove {}: {}",
                    rex::string::PathToUTF8(path), removed.message());
    }
  }
}

std::string JSONEscape(std::string_view text) {
  std::string out;
  for (const char c : text) {
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if (static_cast<unsigned char>(c) < 0x20) {
      out += std::format("\\u{:04x}", static_cast<u32>(c));
    } else {
      out += c;
    }
  }
  return out;
}

// The absolute folder lets LuaLS find reblue.lua from any mod folder.
LuaDocFile LuaRC(const std::filesystem::path &folder) {
  std::error_code ec;
  std::filesystem::path absolute = std::filesystem::absolute(folder, ec);
  if (ec)
    absolute = folder;
  const std::u8string generic = absolute.lexically_normal().generic_u8string();
  const std::string library(generic.begin(), generic.end());
  return {std::string(kLuaRCPath),
          std::format("{{\n"
                      "  \"runtime.version\": \"{}\",\n"
                      "  \"workspace.library\": [\"{}\"]\n"
                      "}}\n",
                      kLuaRuntime, JSONEscape(library))};
}

} // namespace

LuaDocs LuaDocs::Build() {
  LuaDocs docs;
  std::map<std::string, LuaDocGroup> libraries;
  std::map<std::string, LuaDocGroup> classes;
  for (const LuaFunction &function : LuaFunctions()) {
    auto &groups =
        function.kind == LuaKind::kMethod ? classes : libraries;
    LuaDocGroup &group = groups[std::string(function.owner)];
    group.name = function.owner;
    group.functions.push_back(FunctionOf(function));
  }
  for (const LuaClass &c : LuaClasses()) {
    LuaDocGroup &group = classes[std::string(c.name)];
    group.name = c.name;
    for (const LuaFunction &constructor : c.constructors)
      group.constructors.push_back(FunctionOf(constructor));
    for (const LuaField &field : c.fields)
      group.fields.push_back(ValueOf(field));
    for (const LuaOperator &op : c.operators)
      group.operators.push_back({Text(op.expression), Text(op.result),
                                 Text(op.text), Text(op.luaName),
                                 Text(op.luaOperand)});
  }
  for (const LuaField &field : LuaGlobalValues())
    docs.globals.push_back(ValueOf(field));
  for (auto &[name, library] : libraries)
    docs.libraries.push_back(std::move(library));
  for (auto &[name, type] : classes) {
    for (const ClassBase &base : kClassBases)
      if (base.name == name)
        type.base = base.base;
    docs.classes.push_back(std::move(type));
  }

  for (const LuaStruct &s : LuaStructs()) {
    LuaDocStruct out{std::string(s.name), Text(s.text), {}};
    for (const LuaField &field : s.fields)
      out.fields.push_back(ValueOf(field));
    docs.structs.push_back(std::move(out));
  }
  std::sort(docs.structs.begin(), docs.structs.end(),
            [](const LuaDocStruct &a, const LuaDocStruct &b) {
              return a.name < b.name;
            });

  for (const LuaHook &hook : LuaHooks()) {
    LuaDocHook out{std::string(hook.name), Text(hook.text), {}, {}};
    for (const LuaHookArg &arg : hook.args) {
      LuaDocValue v = ReturnOf(arg.type, arg.text, arg.table);
      v.name = Text(arg.name);
      out.args.push_back(std::move(v));
    }
    for (const LuaReturn &ret : hook.returns)
      out.returns.push_back(ReturnOf(ret.type, ret.text, ret.table));
    docs.hooks.push_back(std::move(out));
  }

  for (const MirrorCollection *rows : LuaMods::Collections()) {
    LuaDocCollection out;
    out.name = rows->Lua();
    LuaDocValue id;
    id.name = "id";
    id.type = id.luaType = rows->TextKeyed() ? "string" : "integer";
    id.text = std::format("The key db.{}:Get takes.", out.name);
    out.fields.push_back(std::move(id));
    if (const MirrorComputed *computed = rows->ComputedField()) {
      LuaDocValue value;
      value.name = computed->lua;
      value.type = value.luaType = computed->number ? "integer" : "string";
      if (computed->set) {
        value.set = computed->set->name;
        value.type += ", a " + computed->set->Prefix() + " value";
      }
      value.text = "Computed from the row. The row does not hold it.";
      out.fields.push_back(std::move(value));
    }
    AddRowFields(out.fields, rows->Type(), {});
    if (rows == &GameTables::EffectTable())
      for (const LuaField &field : EffectReadFields())
        out.fields.push_back(ValueOf(field));
    if (rows == &GameTables::SkillTable())
      out.fields.push_back(ValueOf(SkillScriptRead()));
    for (const LuaFunction &method : LuaDB::Methods(*rows))
      out.methods.push_back(FunctionOf(method));
    docs.collections.push_back(std::move(out));
  }

  for (const EnumSet *set : LuaMods::EnumSets()) {
    LuaDocEnum out;
    out.name = set->name;
    out.prefix = set->Prefix();
    out.source = Text(set->source);
    out.bits = set->bits;
    for (const EnumEntry &entry : set->entries)
      out.members.push_back(
          {set->Constant(entry.name), entry.value, Text(entry.text)});
    docs.enums.push_back(std::move(out));
  }

  std::map<std::string, std::vector<LuaDocUse>, std::less<>> uses;
  const auto use = [&uses](const LuaDocValue &value, Page page,
                           const std::string &name, std::string label) {
    if (!value.set.empty())
      uses[value.set].push_back({page, name, std::move(label)});
  };
  const auto arguments = [&use](const LuaDocFunction &function, Page page,
                                const std::string &name) {
    for (const LuaDocValue &arg : function.args)
      use(arg, page, name, function.call + " argument " + arg.name);
  };
  for (const LuaDocGroup &library : docs.libraries)
    for (const LuaDocFunction &function : library.functions)
      arguments(function, Page::kLibrary, library.name);
  for (const LuaDocGroup &type : docs.classes)
    for (const LuaDocFunction &function : type.functions)
      arguments(function, Page::kClass, type.name);
  for (const LuaDocStruct &s : docs.structs)
    for (const LuaDocValue &field : s.fields)
      use(field, Page::kStruct, s.name, s.name + " field " + field.name);
  for (const LuaDocCollection &c : docs.collections) {
    for (const LuaDocValue &field : c.fields)
      use(field, Page::kCollection, c.name,
          "db." + c.name + " row field " + field.name);
    for (const LuaDocFunction &method : c.methods)
      arguments(method, Page::kCollection, c.name);
  }
  for (LuaDocEnum &e : docs.enums)
    if (const auto it = uses.find(e.name); it != uses.end())
      e.uses = std::move(it->second);
  return docs;
}

std::vector<LuaDocFile> LuaDocs::Markdown() const {
  const PageWriter pages(*this);
  std::vector<LuaDocFile> files;
  const auto page = [&files](Page kind, std::string_view name,
                             const auto &write) {
    const std::string path = PagePath(kind, name);
    MarkdownFormat f(path.find('/') == std::string::npos ? "" : "../");
    write(f);
    files.push_back({path, std::move(f.out)});
  };

  page(Page::kIndex, {}, [&](MarkdownFormat &f) {
    f.Heading(1, "reblue Lua API");
    f.Paragraph(f.Text("This page lists every page of the reblue Lua API "
                       "reference, and the files for code editors."));
    for (const auto &[title, items] : pages.Sections(f)) {
      f.Heading(2, title);
      f.List(items);
    }
    f.Heading(2, "Editor files");
    f.List({"[reblue.lua](reblue.lua) holds the LuaLS definitions.",
            std::format("`{}` sets reblue.lua as a library of the Lua "
                        "extension (LuaLS) for VS Code. Copy it into the mods "
                        "folder or into the folder of a mod.",
                        kLuaRCPath),
            std::format("[{0}]({0}) holds the Notepad++ {1} language. Import "
                        "it through Language > User Defined Language > "
                        "Define your language > Import, or copy it into "
                        "`%AppData%\\Notepad++\\userDefineLangs`.",
                        kNotepadLanguagePath, kNotepadLanguage),
            std::format("[{0}]({0}) holds the Notepad++ calltips, with the "
                        "standard Lua functions a mod can call. Copy it into "
                        "the `autoCompletion` folder of the Notepad++ "
                        "install.",
                        kNotepadAutoCompletePath)});
    f.Paragraph(std::format("To use the language, open a mod file and "
                            "select Language > {}.",
                            kNotepadLanguage));
  });
  for (const LuaDocGroup &library : libraries)
    page(Page::kLibrary, library.name,
         [&](MarkdownFormat &f) { pages.Library(f, library); });
  for (const LuaDocGroup &type : classes)
    page(Page::kClass, type.name,
         [&](MarkdownFormat &f) { pages.Class(f, type); });
  page(Page::kHooks, {}, [&](MarkdownFormat &f) { pages.Hooks(f); });
  for (const LuaDocStruct &s : structs)
    page(Page::kStruct, s.name,
         [&](MarkdownFormat &f) { pages.Struct(f, s); });
  for (const LuaDocCollection &c : collections)
    page(Page::kCollection, c.name,
         [&](MarkdownFormat &f) { pages.Collection(f, c); });
  for (const LuaDocEnum &e : enums)
    page(Page::kEnum, e.name, [&](MarkdownFormat &f) { pages.Enum(f, e); });
  return files;
}

LuaDocFile LuaDocs::LuaLS() const {
  std::string out = "---@meta\n\n---@class Enum\n\n";

  for (const LuaDocEnum &e : enums) {
    std::string type = e.prefix;
    type.pop_back();
    out += std::format("---@class {} : Enum\n\n", type);
    for (const LuaDocMember &m : e.members) {
      if (!m.text.empty())
        out += "---" + OneLine(m.text) + "\n";
      out += std::format("---@type {}\n{} = nil\n", type, m.constant);
    }
    out += "\n";
  }

  out += std::format("---@alias {}\n", kHookNameType);
  for (const LuaDocHook &hook : hooks)
    out += std::format("---| \"{}\" # {}\n", hook.name, OneLine(hook.text));
  out += "\n";

  const auto field = [&out](const LuaDocValue &v) {
    out += std::format("---@field {}{} {} {}\n", v.name, v.required ? "" : "?",
                       v.luaType, OneLine(v.text));
  };
  for (const LuaDocStruct &s : structs) {
    if (!s.text.empty())
      out += "---" + OneLine(s.text) + "\n";
    out += "---@class " + s.name + "\n";
    for (const LuaDocValue &v : s.fields)
      field(v);
    out += "\n";
  }

  const auto callback = [](const LuaDocHook &hook) {
    std::string params;
    for (const LuaDocValue &arg : hook.args)
      params += std::format("{}{}: {}{}", params.empty() ? "" : ", ", arg.name,
                            arg.luaType, arg.nilable ? "?" : "");
    std::string type = "fun(" + params + ")";
    for (size_t i = 0; i < hook.returns.size(); ++i)
      type += (i == 0 ? ": " : ", ") + hook.returns[i].luaType + "?";
    return type;
  };

  const auto function = [&out, &callback,
                         this](const LuaDocFunction &fn, std::string_view self,
                               std::string_view rowType) {
    if (!fn.text.empty())
      out += "---" + OneLine(fn.text) + "\n";
    if (std::find(fn.callouts.begin(), fn.callouts.end(), "Deprecated") !=
        fn.callouts.end())
      out += "---@deprecated\n";
    std::string params;
    std::string idType = "any";
    for (const LuaDocValue &arg : fn.args) {
      out += std::format("---@param {}{} {} {}\n", arg.name,
                         Bracketed(arg) ? "?" : "", arg.luaType,
                         OneLine(arg.text));
      params += (params.empty() ? "" : ", ") + arg.name;
      if (arg.name == kHookIDArg)
        idType = arg.luaType;
    }
    for (const LuaDocValue &ret : fn.returns) {
      const std::string type =
          !rowType.empty() && ret.luaType == "DBRow" ? std::string(rowType)
                                                     : ret.luaType;
      out += std::format("---@return {}{} # {}\n", type,
                         ret.nilable ? "?" : "", OneLine(ret.text));
    }
    if (fn.owner == kHookLibrary && fn.name == kHookAddName)
      for (const LuaDocHook &hook : hooks)
        out += std::format(
            "---@overload fun(name: \"{}\", id: {}, fn: {})\n", hook.name,
            idType, callback(hook));
    const std::string name =
        self.empty() ? fn.call
                     : std::format("{}{}{}", self, fn.method ? ":" : ".",
                                   fn.name);
    out += std::format("function {}({}) end\n\n", name, params);
  };

  for (const LuaDocGroup &type : classes) {
    for (const LuaDocFunction &fn : type.constructors)
      function(fn, {}, {});
    out += "---@class " + type.name +
           (type.base.empty() ? "" : " : " + type.base) + "\n";
    for (const LuaDocValue &v : type.fields)
      if (!v.name.starts_with('['))
        out += std::format("---@field {} {} {}\n", v.name, v.luaType,
                           OneLine(v.text));
    for (const LuaDocOperator &op : type.operators)
      if (!op.luaName.empty())
        out += std::format("---@operator {}({}): {}\n", op.luaName,
                           op.luaOperand, op.result);
    out += "local " + type.name + " = {}\n\n";
    for (const LuaDocFunction &fn : type.functions)
      function(fn, type.name, {});
  }

  for (const LuaDocValue &v : globals) {
    out += "---" + OneLine(v.text) + "\n";
    out += std::format("---@type {}\n{} = {}\n\n", v.luaType, v.name,
                       v.luaType == "number"   ? "0"
                       : v.luaType == "string" ? "\"\""
                                               : "nil");
  }

  for (const LuaDocGroup &library : libraries) {
    if (!library.name.empty())
      out += library.name + " = {}\n\n";
    for (const LuaDocFunction &fn : library.functions)
      function(fn, {}, {});
  }

  std::string db = "---@class db\n";
  for (const LuaDocCollection &c : collections) {
    const std::string row = "DBRow." + c.name;
    const std::string table = "DBTable." + c.name;
    const std::string local = "DBTable_" + c.name;
    out += std::format("---@class {} : DBRow\n", row);
    for (const LuaDocValue &v : c.fields)
      if (v.name.find('.') == std::string::npos)
        out += std::format("---@field {} {} {}\n", v.name, v.luaType,
                           OneLine(v.text));
    out += "\n";
    out += std::format("---@class {}\nlocal {} = {{}}\n\n", table, local);
    for (const LuaDocFunction &fn : c.methods)
      function(fn, local, row);
    db += std::format("---@field {} {}\n", c.name, table);
  }
  out += db + "db = {}\n";
  return {"reblue.lua", std::move(out)};
}

LuaDocFile LuaDocs::NotepadAutoComplete() const {
  std::vector<XMLKeyword> keywords = StockKeywords();

  std::map<std::string, std::vector<const LuaDocFunction *>> functions;
  for (const LuaDocGroup &group : libraries)
    for (const LuaDocFunction &fn : group.functions)
      functions[fn.call].push_back(&fn);
  for (const LuaDocGroup &group : classes) {
    for (const LuaDocFunction &fn : group.constructors)
      functions[fn.call].push_back(&fn);
    for (const LuaDocFunction &fn : group.functions)
      functions[fn.call].push_back(&fn);
  }
  for (const LuaDocCollection &c : collections)
    for (const LuaDocFunction &fn : c.methods)
      functions[fn.call].push_back(&fn);

  std::vector<XMLKeyword> ours;
  for (const auto &[name, overloads] : functions) {
    std::string element = std::format(
        "<KeyWord name=\"{}\" func=\"yes\">\n", XMLEscape(name));
    for (const LuaDocFunction *fn : overloads) {
      std::string ret =
          fn->returns.empty() ? "void" : fn->returns.front().luaType;
      if (!fn->returns.empty() && fn->returns.front().nilable)
        ret += '?';
      element += std::format(
          "            <Overload retVal=\"{}\" descr=\"{}\">\n",
          XMLEscape(ret), XMLEscape(OneLine(fn->text)));
      for (const LuaDocValue &arg : fn->args)
        element += std::format(
            "                <Param name=\"{}:{}\" />\n",
            XMLEscape(arg.luaType),
            XMLEscape(Bracketed(arg) ? "[" + arg.name + "]" : arg.name));
      element += "            </Overload>\n";
    }
    element += "        </KeyWord>";
    ours.push_back({name, std::move(element)});
  }
  for (const LuaDocGroup &library : libraries)
    if (!library.name.empty())
      ours.push_back({library.name,
                      std::format("<KeyWord name=\"{}\" func=\"no\" />",
                                  XMLEscape(library.name))});
  ours.push_back({std::string(kDBTable),
                  std::format("<KeyWord name=\"{}\" func=\"no\" />",
                              kDBTable)});
  for (const LuaDocValue &value : globals)
    ours.push_back({value.name,
                    std::format("<KeyWord name=\"{}\" func=\"no\" />",
                                XMLEscape(value.name))});
  for (const LuaDocEnum &e : enums)
    for (const LuaDocMember &m : e.members)
      ours.push_back({m.constant,
                      std::format("<KeyWord name=\"{}\" func=\"no\" />",
                                  XMLEscape(m.constant))});

  std::set<std::string, std::less<>> names;
  for (const XMLKeyword &keyword : ours)
    names.insert(keyword.name);
  std::erase_if(keywords, [&names](const XMLKeyword &keyword) {
    return names.contains(keyword.name);
  });
  std::set<std::string, std::less<>> seen;
  for (XMLKeyword &keyword : ours)
    if (seen.insert(keyword.name).second)
      keywords.push_back(std::move(keyword));

  // Notepad++ looks keywords up in a list sorted the way ignoreCase compares.
  std::stable_sort(keywords.begin(), keywords.end(),
                   [](const XMLKeyword &a, const XMLKeyword &b) {
                     return rex::string::utf8_lower_ascii(a.name) <
                            rex::string::utf8_lower_ascii(b.name);
                   });

  std::string out = std::format("<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\n"
                                "<NotepadPlus>\n"
                                "    <AutoComplete language=\"{}\">\n",
                                kNotepadLanguage);
  out += "        " + std::string(kNotepadEnvironment) + "\n";
  for (const XMLKeyword &keyword : keywords)
    out += "        " + keyword.element + "\n";
  out += "    </AutoComplete>\n</NotepadPlus>\n";
  return {std::string(kNotepadAutoCompletePath), std::move(out)};
}

LuaDocFile LuaDocs::NotepadLanguage() const {
  std::vector<std::string_view> tables;
  for (const LuaDocGroup &library : libraries)
    if (!library.name.empty())
      tables.push_back(library.name);
  if (!collections.empty())
    tables.push_back(kDBTable);
  std::sort(tables.begin(), tables.end());

  std::set<std::string, std::less<>> prefixes;
  for (const LuaDocEnum &e : enums)
    for (const LuaDocMember &m : e.members)
      if (const size_t end = m.constant.find('_'); end != std::string::npos)
        prefixes.insert(m.constant.substr(0, end + 1));

  const auto join = [](const auto &words) {
    std::string out;
    for (const auto &word : words)
      out += (out.empty() ? "" : " ") + XMLEscape(word);
    return out;
  };

  const std::vector<std::pair<std::string_view, std::string>> lists{
      {"Comments", "00-- 01 02((EOL)) 03--[[ 04]]"},
      {"Numbers, prefix1", "0x"},
      {"Numbers, prefix2", ""},
      {"Numbers, extras1", "A B C D E F a b c d e f"},
      {"Numbers, extras2", ""},
      {"Numbers, suffix1", ""},
      {"Numbers, suffix2", ""},
      {"Numbers, range", ""},
      {"Operators1", "( ) [ ] { } + - * / % ^ # = &lt; &gt; ~ , ; : ."},
      {"Operators2", ""},
      {"Folders in code1, open", "function if do repeat"},
      {"Folders in code1, middle", "else elseif"},
      {"Folders in code1, close", "end until"},
      {"Folders in code2, open", "{"},
      {"Folders in code2, middle", ""},
      {"Folders in code2, close", "}"},
      {"Folders in comment, open", ""},
      {"Folders in comment, middle", ""},
      {"Folders in comment, close", ""},
      {"Keywords1", std::string(kLuaReservedWords)},
      {"Keywords2", std::string(kLuaStandardGlobals)},
      {"Keywords3", join(tables)},
      {"Keywords4", join(prefixes)},
      {"Keywords5", ""},
      {"Keywords6", ""},
      {"Keywords7", ""},
      {"Keywords8", ""},
      {"Delimiters", std::string(kNotepadDelimiters)},
  };

  // Keywords4 matches by prefix, the other keyword lists by whole word.
  std::string out = std::format(
      "<NotepadPlus>\n"
      "    <UserLang name=\"{}\" ext=\"\" udlVersion=\"2.1\">\n"
      "        <Settings>\n"
      "            <Global caseIgnored=\"no\" allowFoldOfComments=\"yes\" "
      "foldCompact=\"no\" forcePureLC=\"0\" decimalSeparator=\"0\" />\n"
      "            <Prefix Keywords1=\"no\" Keywords2=\"no\" Keywords3=\"no\" "
      "Keywords4=\"yes\" Keywords5=\"no\" Keywords6=\"no\" Keywords7=\"no\" "
      "Keywords8=\"no\" />\n"
      "        </Settings>\n"
      "        <KeywordLists>\n",
      kNotepadLanguage);
  for (const auto &[name, words] : lists)
    out += std::format("            <Keywords name=\"{}\">{}</Keywords>\n",
                       name, words);
  out += "        </KeywordLists>\n        <Styles>\n";
  for (const NotepadStyle &style : kNotepadStyles)
    out += std::format(
        "            <WordsStyle name=\"{}\" fgColor=\"{}\" bgColor=\"{}\" "
        "colorStyle=\"{}\" fontName=\"\" fontStyle=\"{}\" nesting=\"0\" />\n",
        style.name, style.color, kNotepadBackground, style.colorStyle,
        style.fontStyle);
  out += "        </Styles>\n    </UserLang>\n</NotepadPlus>\n";
  return {std::string(kNotepadLanguagePath), std::move(out)};
}

size_t LuaDocs::Write(const std::filesystem::path &folder) const {
  std::vector<LuaDocFile> files = Markdown();
  files.push_back(LuaLS());
  files.push_back(LuaRC(folder));
  files.push_back(NotepadAutoComplete());
  files.push_back(NotepadLanguage());
  size_t written = 0;
  for (const LuaDocFile &file : files) {
    const std::filesystem::path path = folder / rex::string::to_path(file.path);
    const auto result = rex::platform::WriteHostFile(path, file.text);
    if (!result) {
      REXBD_ERROR("lua docs could not write {}: {}",
                  rex::string::PathToUTF8(path),
                  result.error().GetDescription());
      continue;
    }
    ++written;
  }
  RemoveStalePages(folder, files);
  return written;
}

} // namespace bd::engine
