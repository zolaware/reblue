/**
 * @file    core/settings_migration.cpp
 * @brief   The config steps, in version order, and the stamp recording which
 *          of them a config has already been through.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "core/settings_migration.h"

#include <filesystem>
#include <format>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <rex/platform/file.h>
#include <rex/settings_registry.h>
#include <rex/types.h>

#include "core/cvar_table.h"
#include "core/logging.h"
#include "core/toml_file.h"
#include "gpu/gpu.h"
#include "platform/platform.h"

namespace bd {
namespace {

constexpr i32 kConfigVersion = 4;

struct Step {
  i32 version;
  const char *what;
  void (*Apply)();
};

bool ConfigWasLoaded() {
  for (const rex::SettingBase *setting : rex::GetSettingsRegistry().Enumerate()) {
    if (setting->GetLayer() == rex::SettingLayer::kFile)
      return true;
  }
  return false;
}

void SplitWindowSizeFromResolution() {
  rex::ui::IUISystem *ui = platform::UI();
  if (!ui)
    return;
  rex::ui::UISettings &settings = ui->GetSettings();
  const auto setByPlayer = [](const rex::SettingBase &setting) {
    return setting.GetLayer() > rex::SettingLayer::kTitle;
  };
  if (setByPlayer(settings.resolution) || !setByPlayer(settings.window_width))
    return;
  const i32 w = settings.window_width.Get();
  const i32 h = settings.window_height.Get();
  if (w <= 0 || h <= 0)
    return;
  (void)settings.resolution.Set(rex::SettingLayer::kRuntime,
                                std::to_string(w) + "x" + std::to_string(h));
}

void PreserveUngatedPostAndReflections() {
  CvarSet("bd.bloom_quality",
          std::to_string(static_cast<i32>(gpu::BloomQuality::High)));
  CvarSet("bd.reflection_quality",
          std::to_string(static_cast<i32>(gpu::ReflectionQuality::High)));
}

// Version 3 moved every key into a [scope] table. RewriteFile carries the file
// itself, so no registry step exists for it.
constexpr Step kSteps[] = {
    {1, "window size split from render resolution",
     SplitWindowSizeFromResolution},
    {2, "post and reflection cost held at what it was",
     PreserveUngatedPostAndReflections}};

constexpr std::string_view kReblueBareKeys[] = {"profile", "config_version",
                                                "no_installer"};

constexpr std::string_view kRetiredBackBind = "back";
constexpr std::string_view kBackBindHeirs[] = {"quit_menu", "reset_defaults",
                                               "install_content"};

// The scoped spelling of a flat key, or empty when the key is dropped.
std::string ScopedName(std::string_view key) {
  if (key.find('.') != std::string_view::npos)
    return std::string(key);
  if (key.starts_with("bd_"))
    return "bd." + std::string(key.substr(3));
  if (key.starts_with("bind_"))
    return "bind." + std::string(key.substr(5));
  for (std::string_view bare : kReblueBareKeys) {
    if (bare == key)
      return "bd." + std::string(key);
  }
  return {};
}

} // namespace

void SettingsMigration::RewriteFile(const std::filesystem::path &file) {
  auto loaded = LoadTOML(file);
  if (!loaded)
    return;
  toml::table &parsed = *loaded;

  toml::table out;
  std::vector<std::string> dropped;
  bool moved = false;
  for (auto &&[key, node] : parsed) {
    if (const toml::table *table = node.as_table()) {
      toml::table copy = *table;
      if (toml::table *existing = out[key.str()].as_table()) {
        for (auto &&[leaf, value] : copy)
          existing->insert_or_assign(leaf, value);
      } else {
        out.insert(key.str(), std::move(copy));
      }
      continue;
    }
    const std::string name = ScopedName(key.str());
    if (name.empty()) {
      if (rex::GetSettingsRegistry().IsAlias(key.str())) {
        node.visit([&](auto &value) {
          out.insert_or_assign(std::string(key.str()), value);
        });
        continue;
      }
      dropped.emplace_back(key.str());
      continue;
    }
    const auto dot = name.find('.');
    const std::string scope = name.substr(0, dot);
    const std::string leaf = name.substr(dot + 1);
    toml::table *target = out[scope].as_table();
    if (!target) {
      out.insert(scope, toml::table{});
      target = out[scope].as_table();
    }
    node.visit([&](auto &value) { target->insert_or_assign(leaf, value); });
    moved = true;
  }
  if (toml::table *scope = out["bd"].as_table()) {
    if (const toml::node *post = scope->get("post_quality")) {
      if (!scope->contains("bloom_quality"))
        post->visit([&](auto &value) {
          scope->insert_or_assign("bloom_quality", value);
        });
      scope->erase("post_quality");
      moved = true;
    }
  }
  if (toml::table *scope = out["bind"].as_table()) {
    if (const toml::node *back = scope->get(kRetiredBackBind)) {
      for (std::string_view heir : kBackBindHeirs) {
        if (!scope->contains(heir))
          back->visit([&](auto &value) {
            scope->insert_or_assign(std::string(heir), value);
          });
      }
      scope->erase(kRetiredBackBind);
      moved = true;
    }
  }
  if (!moved && dropped.empty())
    return;

  std::error_code ec;
  std::filesystem::copy_file(
      file, std::filesystem::path(file).concat(".pre-scoped"),
      std::filesystem::copy_options::skip_existing, ec);
  std::ostringstream text;
  text << out;
  if (auto written = rex::platform::WriteHostFile(file, text.str());
      !written) {
    REXBD_WARN("config {} could not be rewritten: {}", file.string(),
               written.error().message);
    return;
  }
  REXBD_INFO("config {} rewritten with scoped keys", file.string());
  for (const std::string &key : dropped)
    REXBD_INFO("config dropped '{}', no longer a setting", key);
}

void SettingsMigration::Apply() {
  const i32 from = bd::cvars::Get().config_version.Get();
  if (from >= kConfigVersion)
    return;
  if (ConfigWasLoaded()) {
    for (const Step &step : kSteps) {
      if (step.version <= from)
        continue;
      step.Apply();
      REXBD_INFO("config migrated to v{}: {}", step.version, step.what);
    }
  }
  CvarSet("bd.config_version", std::to_string(kConfigVersion));
}

rex::Result<void>
SettingsMigration::WriteNewFile(const std::filesystem::path &file) {
  const std::string_view name = bd::cvars::Get().config_version.GetName();
  const size_t dot = name.rfind('.');
  return rex::platform::WriteHostFile(
      file, std::format("[{}]\n{} = {}\n", name.substr(0, dot),
                        name.substr(dot + 1), kConfigVersion));
}

} // namespace bd
