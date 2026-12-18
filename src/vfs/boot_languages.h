/**
 * @file    vfs/boot_languages.h
 * @brief   The [Language] and [Voice] lines of bd_boot.ini.
 *
 * @copyright Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *            All rights reserved.
 * @license   BSD 3-Clause License
 *            See LICENSE file in the project root for full license text.
 */
#pragma once

#include <filesystem>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace rex::filesystem {
class IContainerImage;
struct ContainerNode;
} // namespace rex::filesystem

namespace bd::vfs {

class Paths;

class BootLanguages {
public:
  // Every install keeps it, so it is never removable.
  static constexpr std::string_view kRequired = "us";

  // Where a language's files sit, relative to the game root. The archives
  // every language shares hold a language's records only on its original
  // disc set. A language added from another set keeps them in its own text
  // and voice archives.
  struct LanguageFiles {
    std::filesystem::path pack, memory, stream, textArchive, voiceArchive;
  };
  static LanguageFiles Files(std::string_view code);

  // The record names in the game's pack/!necessity.ipk and in every added
  // language's archives, and the file names under the !necessity folder of
  // every mod and content pack, enabled or not. Empty when !necessity.ipk is
  // missing or unreadable.
  static std::set<std::string> BootRecords(const Paths &paths);

  // Whether the install holds text language 'code' whole. That is its packmem
  // archive, and the !necessity text tables and font named in 'records' from
  // BootRecords. Without a table the engine stops with a file load error, and
  // without the font it draws no text.
  static bool HasCompleteText(const Paths &paths,
                              const std::set<std::string> &records,
                              std::string_view code);

  // Removes the packmem archive, the text archive and the [Language] entry of
  // each text language the install does not hold whole. Its voice stays.
  // Returns the codes removed. A required language is never removed, and
  // nothing is removed when !necessity.ipk cannot be read.
  static std::vector<std::string> RemoveIncomplete(const Paths &paths);

  static BootLanguages FromIni(std::string_view text);
  static BootLanguages FromFile(const std::filesystem::path &file);
  static BootLanguages
  FromDisc(const rex::filesystem::IContainerImage &container,
           const rex::filesystem::ContainerNode &root);

  // The text and voice lines of every part, in part order, without repeats,
  // and every language a part requires.
  static BootLanguages Union(std::span<const BootLanguages> parts);

  const std::vector<std::string> &Text() const { return text_; }
  const std::vector<std::string> &Voice() const { return voice_; }
  const std::vector<std::string> &Movie() const { return movie_; }
  std::set<std::string> All() const;
  bool HasText(std::string_view code) const;
  bool HasVoice(std::string_view code) const;

  bool Removable(const std::string &code) const;

  std::set<std::string> Missing(const BootLanguages &disc) const;
  bool Add(const BootLanguages &disc, const std::set<std::string> &langs);
  bool Remove(const std::string &code);
  bool Keep(const std::set<std::string> &text,
            const std::set<std::string> &voice);
  void SetMovie(const std::vector<std::string> &codes) { movie_ = codes; }
  bool Flush(const std::filesystem::path &file) const;

private:
  std::vector<std::string> text_, voice_, movie_;
  std::set<std::string> required_;
};

} // namespace bd::vfs
