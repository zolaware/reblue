/**
 * @file    vfs/boot_languages.cpp
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#include "vfs/boot_languages.h"

#include <rex/filesystem/stfs.h>
#include <rex/platform/file.h>
#include <rex/string/text.h>

#include <algorithm>
#include <array>
#include <format>
#include <iterator>
#include <system_error>

#include "core/i18n.h"
#include "core/logging.h"
#include "core/xcontent.h"
#include "vfs/mounts.h"
#include "vfs/vfs.h"

namespace bd::vfs {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view kTextTag = "[Language]";
constexpr std::string_view kVoiceTag = "[Voice]";
constexpr std::string_view kMovieTag = "[MovieVoice]";

constexpr std::array<std::string_view, 3> kSingleCodeTags = {
    "[DefaultLanguage]", "[BGM]", "[Lip]"};

constexpr std::string_view kNecessityArchive = "!necessity.ipk";

// Under pack, where ShippedPackMount serves their records.
constexpr std::string_view kAddedLanguageDir = "languages";

constexpr std::string_view kNecessityDir = "!necessity";

// The engine loads these by locale from !necessity, and packmem_xx.ipk holds
// none of them. Every original text language of the US_DE_ES, US_FR_JP and
// KR_JP_TW discs carries all of them. KR_JP_TW has no font_01_01_tw.kng. The
// list leaves the .kng out.
struct BootRecord {
  std::string_view stem;
  std::string_view extension;
};
constexpr std::array<BootRecord, 6> kBootRecords = {{
    {"common_", ".u16"},
    {"namelist_chr_", ".u16"},
    {"namelist_map_", ".u16"},
    {"sdw_fix_new_", ".u16"},
    {"font_01_01_", ".dds"},
    {"font_01_01_", ".gly"},
}};

bool AddArchiveNames(const fs::path &path, std::set<std::string> &out) {
  const auto archive = IPKMount::Open(path);
  if (!archive)
    return false;
  for (const Key &key : archive->Keys()) {
    const std::string_view name = key.str();
    const size_t slash = name.rfind('\\');
    out.emplace(slash == std::string_view::npos ? name
                                                : name.substr(slash + 1));
  }
  return true;
}

void AddOverlayNames(const fs::path &root, std::set<std::string> &out) {
  std::error_code ec;
  for (fs::directory_iterator it(root, ec), end; !ec && it != end;
       it.increment(ec)) {
    const fs::path necessity = it->path() / kNecessityDir;
    std::error_code probe;
    if (!fs::is_directory(necessity, probe))
      continue;
    std::error_code walk;
    for (fs::recursive_directory_iterator
             file(necessity, fs::directory_options::skip_permission_denied,
                  walk),
         last;
         !walk && file != last; file.increment(walk)) {
      if (file->is_regular_file(probe))
        out.insert(rex::string::utf8_lower_ascii(
            rex::string::PathToUTF8(file->path().filename())));
    }
  }
}

bool IsKnownLang(std::string_view code) {
  return std::any_of(
      I18N::kLocales.begin(), I18N::kLocales.end(),
      [code](const I18N::LocaleInfo &locale) { return locale.lower == code; });
}

std::vector<std::string> SplitLangCodes(std::string_view rest) {
  std::vector<std::string> out;
  for (const std::string_view part :
       rex::string::utf8_split(rest, " \t\r\n\v\f", true)) {
    std::string token = rex::string::utf8_lower_ascii(part);
    if (IsKnownLang(token))
      out.push_back(std::move(token));
  }
  return out;
}

void AppendUnique(std::vector<std::string> &dst, const std::string &code) {
  if (std::find(dst.begin(), dst.end(), code) == dst.end())
    dst.push_back(code);
}

std::string JoinUpper(const std::vector<std::string> &codes) {
  std::string out;
  for (const auto &code : codes) {
    if (!out.empty())
      out += ' ';
    out += rex::string::utf8_upper_ascii(code);
  }
  return out;
}

std::string TagLine(std::string_view tag,
                    const std::vector<std::string> &codes) {
  std::string out(tag);
  out += '\t';
  out += JoinUpper(codes);
  return out;
}

bool RewriteTagLine(std::string &line, std::string_view tag,
                    const std::vector<std::string> &codes) {
  std::string_view body(line);
  const bool cr = !body.empty() && body.back() == '\r';
  if (cr)
    body.remove_suffix(1);
  if (body.rfind(tag, 0) != 0)
    return false;
  line = TagLine(tag, codes);
  if (cr)
    line += '\r';
  return true;
}

std::vector<std::string> SplitLines(const std::string &text) {
  std::vector<std::string> lines;
  size_t start = 0;
  while (true) {
    const size_t nl = text.find('\n', start);
    if (nl == std::string::npos) {
      lines.push_back(text.substr(start));
      break;
    }
    lines.push_back(text.substr(start, nl - start));
    start = nl + 1;
  }
  return lines;
}

bool Carries(const std::vector<std::string> &line, std::string_view code) {
  return std::find(line.begin(), line.end(), code) != line.end();
}

} // namespace

BootLanguages::LanguageFiles BootLanguages::Files(std::string_view code) {
  const std::string lang(code);
  const fs::path added = fs::path("pack") / kAddedLanguageDir;
  return {.pack = fs::path("pack") / ("packmem_" + lang + ".ipk"),
          .memory = "snd_memory_" + lang,
          .stream = "snd_stream_" + lang,
          .textArchive = added / (lang + "_text.ipk"),
          .voiceArchive = added / (lang + "_voice.ipk")};
}

std::set<std::string> BootLanguages::BootRecords(const Paths &paths) {
  std::set<std::string> out;
  const fs::path pack = paths.Game() / "pack";
  if (!AddArchiveNames(pack / kNecessityArchive, out))
    return {};

  std::error_code ec;
  for (fs::directory_iterator it(pack / kAddedLanguageDir, ec), end;
       !ec && it != end; it.increment(ec)) {
    if (rex::string::utf8_lower_ascii(
            rex::string::PathToUTF8(it->path().extension())) == ".ipk")
      AddArchiveNames(it->path(), out);
  }
  if (!paths.Mods().empty())
    AddOverlayNames(paths.Mods(), out);
  if (const fs::path cache = paths.Cache(); !cache.empty())
    AddOverlayNames(cache / "content", out);
  return out;
}

bool BootLanguages::HasCompleteText(const Paths &paths,
                                    const std::set<std::string> &records,
                                    std::string_view code) {
  std::error_code ec;
  if (!fs::is_regular_file(paths.Game() / Files(code).pack, ec))
    return false;
  return std::all_of(kBootRecords.begin(), kBootRecords.end(),
                     [&records, code](const BootRecord &record) {
                       return records.contains(std::format(
                           "{}{}{}", record.stem, code, record.extension));
                     });
}

std::vector<std::string> BootLanguages::RemoveIncomplete(const Paths &paths) {
  std::vector<std::string> removed;
  const std::set<std::string> records = BootRecords(paths);
  if (records.empty())
    return removed;

  const fs::path ini = paths.Game() / "bd_boot.ini";
  BootLanguages installed = FromFile(ini);
  const std::vector<std::string> text = installed.text_;
  for (const std::string &code : text) {
    if (!installed.Removable(code) || HasCompleteText(paths, records, code))
      continue;

    REXBD_ERROR("Removing the incomplete {} text. The install lacks part of "
                "its text files.",
                rex::string::utf8_upper_ascii(code));
    const LanguageFiles files = Files(code);
    for (const fs::path &file : {files.pack, files.textArchive}) {
      std::error_code ec;
      fs::remove(paths.Game() / file, ec);
      if (ec)
        REXBD_ERROR("Could not remove '{}' ({})",
                    (paths.Game() / file).string(), ec.message());
    }

    std::erase(installed.text_, code);
    removed.push_back(code);
  }

  if (!removed.empty() && !installed.Flush(ini))
    REXBD_ERROR("Could not rewrite '{}'", ini.string());
  return removed;
}

BootLanguages BootLanguages::FromIni(std::string_view text) {
  BootLanguages out;
  size_t start = 0;
  for (size_t i = 0; i <= text.size(); ++i) {
    if (i != text.size() && text[i] != '\n')
      continue;
    std::string_view line = text.substr(start, i - start);
    start = i + 1;
    if (!line.empty() && line.back() == '\r')
      line.remove_suffix(1);
    if (line.empty() || line.front() == ';')
      continue;

    std::vector<std::string> *dst = nullptr;
    std::string_view tag;
    if (line.rfind(kTextTag, 0) == 0) {
      dst = &out.text_;
      tag = kTextTag;
    } else if (line.rfind(kVoiceTag, 0) == 0) {
      dst = &out.voice_;
      tag = kVoiceTag;
    } else if (line.rfind(kMovieTag, 0) == 0) {
      dst = &out.movie_;
      tag = kMovieTag;
    } else {
      for (auto single : kSingleCodeTags) {
        if (line.rfind(single, 0) != 0)
          continue;
        const auto codes = SplitLangCodes(line.substr(single.size()));
        if (!codes.empty())
          out.required_.insert(codes.front());
        break;
      }
      continue;
    }

    for (const auto &code : SplitLangCodes(line.substr(tag.size())))
      AppendUnique(*dst, code);
  }
  if (out.movie_.empty())
    out.movie_ = out.voice_;
  return out;
}

BootLanguages BootLanguages::FromFile(const fs::path &file) {
  const auto bytes = rex::platform::ReadHostFile(file);
  if (!bytes)
    return BootLanguages();
  return FromIni(std::string_view(reinterpret_cast<const char *>(bytes->data()),
                                  bytes->size()));
}

BootLanguages
BootLanguages::FromDisc(const rex::filesystem::IContainerImage &container,
                        const rex::filesystem::ContainerNode &root) {
  const auto *entry = bd::FindEntry(container, root, "bd_boot.ini");
  if (entry == nullptr)
    return BootLanguages();
  return FromIni(bd::ReadEntry(container, *entry));
}

BootLanguages BootLanguages::Union(std::span<const BootLanguages> parts) {
  BootLanguages out;
  for (const BootLanguages &part : parts) {
    out.Add(part, part.All());
    out.required_.insert(part.required_.begin(), part.required_.end());
  }
  return out;
}

std::set<std::string> BootLanguages::All() const {
  std::set<std::string> out(text_.begin(), text_.end());
  out.insert(voice_.begin(), voice_.end());
  return out;
}

bool BootLanguages::HasText(std::string_view code) const {
  return Carries(text_, code);
}

bool BootLanguages::HasVoice(std::string_view code) const {
  return Carries(voice_, code);
}

bool BootLanguages::Removable(const std::string &code) const {
  return code != kRequired && required_.count(code) == 0;
}

std::set<std::string> BootLanguages::Missing(const BootLanguages &disc) const {
  std::set<std::string> out;
  auto scan = [&out](const std::vector<std::string> &src,
                     const std::vector<std::string> &mine) {
    for (const auto &code : src) {
      if (std::find(mine.begin(), mine.end(), code) == mine.end())
        out.insert(code);
    }
  };
  scan(disc.text_, text_);
  scan(disc.voice_, voice_);
  return out;
}

bool BootLanguages::Add(const BootLanguages &disc,
                        const std::set<std::string> &langs) {
  bool changed = false;
  auto merge = [&langs, &changed](const std::vector<std::string> &src,
                                  std::vector<std::string> &dst) {
    for (const auto &code : src) {
      if (langs.count(code) == 0)
        continue;
      if (std::find(dst.begin(), dst.end(), code) != dst.end())
        continue;
      dst.push_back(code);
      changed = true;
    }
  };
  merge(disc.text_, text_);
  merge(disc.voice_, voice_);
  return changed;
}

bool BootLanguages::Remove(const std::string &code) {
  bool changed = false;
  auto drop = [&code, &changed](std::vector<std::string> &dst) {
    const auto it = std::find(dst.begin(), dst.end(), code);
    if (it == dst.end())
      return;
    dst.erase(it);
    changed = true;
  };
  drop(text_);
  drop(voice_);
  return changed;
}

bool BootLanguages::Keep(const std::set<std::string> &text,
                         const std::set<std::string> &voice) {
  bool changed = false;
  auto prune = [&changed](std::vector<std::string> &dst,
                          const std::set<std::string> &keep) {
    const auto it = std::remove_if(
        dst.begin(), dst.end(),
        [&keep](const std::string &code) { return keep.count(code) == 0; });
    if (it == dst.end())
      return;
    dst.erase(it, dst.end());
    changed = true;
  };
  prune(text_, text);
  prune(voice_, voice);
  return changed;
}

bool BootLanguages::Flush(const fs::path &file) const {
  const auto bytes = rex::platform::ReadHostFile(file);
  if (!bytes)
    return false;
  const std::string text(bytes->begin(), bytes->end());

  std::vector<std::string> lines = SplitLines(text);
  bool has_text = false;
  bool has_voice = false;
  bool has_movie = false;
  for (auto &line : lines) {
    if (!has_text && RewriteTagLine(line, kTextTag, text_)) {
      has_text = true;
      continue;
    }
    if (!has_voice && RewriteTagLine(line, kVoiceTag, voice_)) {
      has_voice = true;
      continue;
    }
    if (!has_movie && RewriteTagLine(line, kMovieTag, movie_))
      has_movie = true;
  }

  std::string out;
  for (size_t i = 0; i < lines.size(); ++i) {
    if (i != 0)
      out += '\n';
    out += lines[i];
  }
  if (!has_text || !has_voice || !has_movie) {
    if (!out.empty() && out.back() != '\n')
      out += "\r\n";
    if (!has_text) {
      out += TagLine(kTextTag, text_);
      out += "\r\n";
    }
    if (!has_voice) {
      out += TagLine(kVoiceTag, voice_);
      out += "\r\n";
    }
    if (!has_movie) {
      out += TagLine(kMovieTag, movie_);
      out += "\r\n";
    }
  }

  return rex::platform::WriteHostFile(file, out).has_value();
}

} // namespace bd::vfs
