/**
 * @file    engine/lua/lua_docs.h
 * @brief   The Lua API reference, read from the function, hook, struct,
 *          collection and enum tables and written as Markdown pages, a LuaLS
 *          definition file, a VS Code .luarc.json and the Notepad++ lua.reblue
 *          language and autocomplete files.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 */
#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

#include <rex/types.h>

namespace bd::engine {

// An argument, a table field, a row field, a return value or a hook argument.
// type is the text the pages show and luaType the type LuaLS reads. table
// names the LuaDocStruct the value is, and set the LuaDocEnum it holds a
// member of.
struct LuaDocValue {
  std::string name;
  std::string type;
  std::string luaType;
  std::string table;
  std::string set;
  std::string fallback;
  std::string text;
  std::string requiredText; // shown in place of Yes, never set with required
  bool required = false;
  bool nilable = false;
};

struct LuaDocFunction {
  std::string owner;
  std::string name;
  std::string call; // "party.GetLowestHP", "Entity:SetPos"
  bool method = false;
  std::vector<LuaDocValue> args;
  std::vector<LuaDocValue> returns;
  std::string text;
  std::vector<std::string> callouts;
  std::string calloutText;
  std::string added;
};

struct LuaDocOperator {
  std::string expression;
  std::string result;
  std::string text;
  std::string luaName;
  std::string luaOperand;
};

// A library, empty name for the globals, or a class with the class it
// inherits from.
struct LuaDocGroup {
  std::string name;
  std::string base;
  std::vector<LuaDocFunction> constructors;
  std::vector<LuaDocValue> fields;
  std::vector<LuaDocOperator> operators;
  std::vector<LuaDocFunction> functions;
};

struct LuaDocStruct {
  std::string name;
  std::string text;
  std::vector<LuaDocValue> fields;
};

struct LuaDocHook {
  std::string name;
  std::string text;
  std::vector<LuaDocValue> args;
  std::vector<LuaDocValue> returns;
};

struct LuaDocCollection {
  std::string name;
  std::vector<LuaDocValue> fields;
  std::vector<LuaDocFunction> methods;
};

struct LuaDocMember {
  std::string constant;
  u32 value = 0;
  std::string text;
};

enum class LuaDocPage : u8 {
  kIndex,
  kLibrary,
  kClass,
  kStruct,
  kCollection,
  kEnum,
  kHooks,
};

struct LuaDocUse {
  LuaDocPage page = LuaDocPage::kIndex;
  std::string name;
  std::string label;
};

struct LuaDocEnum {
  std::string name;
  std::string prefix; // "COMMAND_"
  std::string source;
  bool bits = false;
  std::vector<LuaDocMember> members;
  std::vector<LuaDocUse> uses;
};

// path is relative to the output folder, with forward slashes.
struct LuaDocFile {
  std::string path;
  std::string text;
};

struct LuaDocs {
  std::vector<LuaDocGroup> libraries;
  std::vector<LuaDocGroup> classes;
  std::vector<LuaDocStruct> structs;
  std::vector<LuaDocHook> hooks;
  std::vector<LuaDocCollection> collections;
  std::vector<LuaDocEnum> enums;
  std::vector<LuaDocValue> globals;

  // Engine thread. Reads every table of the Lua API once.
  static LuaDocs Build();

  // index.md and one page per library, class, struct, collection and enum
  // set, and hooks.md.
  std::vector<LuaDocFile> Markdown() const;
  LuaDocFile LuaLS() const;
  LuaDocFile NotepadAutoComplete() const;
  LuaDocFile NotepadLanguage() const;

  // Writes every file under folder, logging each that fails, and returns how
  // many were written.
  size_t Write(const std::filesystem::path &folder) const;
};

} // namespace bd::engine
