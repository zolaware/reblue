/**
 * @file    core/settings.cpp
 * @license BSD 3-Clause, see LICENSE
 */
#include "core/settings.h"

#include "core/cvar_table.h"

#include "core/build_info.h"

#include <filesystem>
#include <string>

#include <rex/path_settings.h>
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
  auto found = rex::GetSettingsRegistry().Find(name);
  return found ? *found : nullptr;
}

bool CvarSet(std::string_view name, std::string_view value) {
  return rex::GetSettingsRegistry().SetText(name, value).has_value();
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
  return rex::GetSettingsRegistry().Reset(name).has_value();
}

rex::Result<void> SaveConfig(const std::filesystem::path &file) {
  return rex::GetSettingsRegistry().Save(file);
}

namespace cvars {

Table &Table::Get() {
  static Table *table = new Table();
  return *table;
}

} // namespace cvars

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
