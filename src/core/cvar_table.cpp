/**
 * @file    core/cvar_table.cpp
 * @license BSD 3-Clause, see LICENSE
 */
#include "core/settings.h"

#include "core/cvar_table.h"

#include "core/build_info.h"
#include "core/logging.h"

#include <filesystem>
#include <string>
#include <utility>

#include <rex/settings_registry.h>
#include <rex/title.h>

namespace bd {
namespace {

UpdateChannel ChannelOfName(const std::string &name) {
  return name == ToString(UpdateChannel::Nightly) ? UpdateChannel::Nightly
                                                  : UpdateChannel::Stable;
}

} // namespace

rex::SettingBase *FindSetting(std::string_view name) {
  auto found = REX_SETTINGS().Find(name);
  return found ? *found : nullptr;
}

bool CvarSet(std::string_view name, std::string_view value) {
  return REX_SETTINGS().SetText(name, value).has_value();
}

std::string CvarGet(std::string_view name) {
  const rex::SettingBase *setting = FindSetting(name);
  return setting ? setting->GetText() : std::string();
}

bool CvarIsSet(std::string_view name) {
  const rex::SettingBase *setting = FindSetting(name);
  return setting && setting->GetLayer() > rex::SettingLayer::kTitle;
}

bool CvarReset(std::string_view name) {
  return REX_SETTINGS().Reset(name).has_value();
}

namespace cvars {

Table &Table::Get() {
  static Table *table = new Table();
  return *table;
}

SsScatterTable &SsScatterTable::Get() {
  static SsScatterTable *table = new SsScatterTable();
  return *table;
}

AOTable &AOTable::Get() {
  static AOTable *table = new AOTable();
  return *table;
}

void Table::SetProfile(std::filesystem::path config_file) {
  config_file_ = std::move(config_file);
}

void Table::Flush() {
  if (config_file_.empty())
    return;
  if (auto saved = REX_SETTINGS().Save(config_file_); !saved)
    REXBD_WARN("config save failed: {}", saved.error().message);
}

} // namespace cvars

rex::Result<void> commands::SsScatterReset(std::string_view) {
  for (rex::SettingBase *setting :
       cvars::SsScatterTable::Get().GetOwnedSettings())
    CvarReset(setting->GetName());
  return rex::Ok();
}

rex::Result<void> commands::AOReset(std::string_view) {
  for (rex::SettingBase *setting : cvars::AOTable::Get().GetOwnedSettings())
    CvarReset(setting->GetName());
  return rex::Ok();
}

const char *ToString(UpdateChannel channel) {
  switch (channel) {
  case UpdateChannel::Nightly:
    return "nightly";
  case UpdateChannel::Stable:
    break;
  }
  return "stable";
}

UpdateChannel GetUpdateChannel() {
  return ChannelOfName(bd::cvars::Get().update_channel.Get());
}

std::string GetUpdateURL() {
  const std::string base = bd::cvars::Get().update_base.Get();
  return base.empty() ? std::string()
                      : base + "/manifest/" + ToString(GetUpdateChannel()) +
                            ".toml";
}

} // namespace bd
