/**
 * @file    vfs/file_system.cpp
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 * @license     BSD 3-Clause - see LICENSE
 */
#include "vfs/file_system.h"

#include <algorithm>
#include <iterator>
#include <unordered_set>

#include <rex/platform/file.h>
#include <rex/string/text.h>

#include "core/logging.h"

namespace bd::vfs {

namespace {

// A row already in the table is recognized the way ShadowForge recognizes it
// when it bakes one: whole line, surrounding whitespace dropped, ASCII case
// folded.
std::string Fold(std::string_view row) {
  return rex::string::utf8_lower_ascii(rex::string::Trim(row));
}

// The last row and its line break when that row is keyed -1, else empty.
std::string_view Terminator(std::string_view text) {
  size_t end = text.size();
  while (end > 0 && (text[end - 1] == '\n' || text[end - 1] == '\r'))
    --end;
  if (end == 0)
    return {};
  const size_t nl = text.rfind('\n', end - 1);
  const size_t start = nl == std::string_view::npos ? 0 : nl + 1;
  const std::string_view row = text.substr(start, end - start);
  if (row.size() < 2 || row[0] != '-' || row[1] != '1' ||
      (row.size() > 2 && row[2] != ','))
    return {};
  return text.substr(start);
}

} // namespace

TableText TableText::Decode(std::span<const u8> bytes) {
  TableText out;
  if (bytes.size() >= 2 && bytes[0] == 0xFE && bytes[1] == 0xFF)
    out.encoding_ = Encoding::UTF16BE;
  else if (bytes.size() >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE)
    out.encoding_ = Encoding::UTF16LE;

  if (out.encoding_ == Encoding::ShiftJIS) {
    out.text_ = rex::string::ShiftJISToUTF8(std::string_view(
        reinterpret_cast<const char *>(bytes.data()), bytes.size()));
    return out;
  }

  const bool big = out.encoding_ == Encoding::UTF16BE;
  std::u16string wide;
  wide.reserve(bytes.size() / 2);
  for (size_t i = 2; i + 1 < bytes.size(); i += 2) {
    const u8 first = bytes[i];
    const u8 second = bytes[i + 1];
    wide.push_back(static_cast<char16_t>(big ? (first << 8) | second
                                             : (second << 8) | first));
  }
  out.text_ = rex::string::ToUTF8(wide);
  return out;
}

std::vector<std::string_view> TableText::Rows() const {
  std::vector<std::string_view> rows;
  const std::string_view text = text_;
  for (size_t at = 0; at < text.size();) {
    const size_t nl = text.find('\n', at);
    std::string_view row =
        text.substr(at, nl == std::string_view::npos ? std::string_view::npos
                                                     : nl - at);
    if (!row.empty() && row.back() == '\r')
      row.remove_suffix(1);
    rows.push_back(row);
    if (nl == std::string_view::npos)
      break;
    at = nl + 1;
  }
  return rows;
}

std::vector<std::string> TableText::Cells(std::string_view row) {
  std::vector<std::string> cells;
  std::string cell;
  bool quoted = false;
  for (size_t i = 0; i < row.size(); ++i) {
    const char c = row[i];
    if (quoted) {
      if (c != '"') {
        cell.push_back(c);
      } else if (i + 1 < row.size() && row[i + 1] == '"') {
        cell.push_back('"');
        ++i;
      } else {
        quoted = false;
      }
    } else if (c == '"') {
      quoted = true;
    } else if (c == ',') {
      cells.push_back(std::move(cell));
      cell.clear();
    } else {
      cell.push_back(c);
    }
  }
  cells.push_back(std::move(cell));
  return cells;
}

std::vector<u8> TableText::Encode(std::string_view text) const {
  if (encoding_ == Encoding::ShiftJIS) {
    const std::string narrow = rex::string::UTF8ToShiftJIS(text);
    return std::vector<u8>(narrow.begin(), narrow.end());
  }

  const bool big = encoding_ == Encoding::UTF16BE;
  const std::u16string wide = rex::string::ToUTF16(text);
  std::vector<u8> bytes;
  bytes.reserve(2 + wide.size() * 2);
  const auto put = [&bytes, big](char16_t c) {
    const u8 hi = static_cast<u8>(c >> 8);
    const u8 lo = static_cast<u8>(c & 0xFF);
    bytes.push_back(big ? hi : lo);
    bytes.push_back(big ? lo : hi);
  };
  put(u'﻿');
  for (const char16_t c : wide)
    put(c);
  return bytes;
}

const char *ToString(MountKind kind) {
  switch (kind) {
  case MountKind::Generated:
    return "generated";
  case MountKind::Loose:
    return "loose";
  case MountKind::Archive:
    return "archive";
  case MountKind::ShippedPack:
    return "shipped-pack";
  }
  return "?";
}

void FileSystem::Add(std::string name, int priority,
                     std::shared_ptr<Mount> mount) {
  if (!mount)
    return;

  REXBD_DEBUG("vfs mount '{}' prio {} {} ({} keys)", name, priority,
              ToString(mount->Kind()), mount->KeyCount());
  Insert({std::move(name), priority, 0, std::move(mount), nullptr});
}

void FileSystem::AddPatch(std::string name, int priority, DbRows rows) {
  if (rows.empty())
    return;

  DbRows aliased;
  for (const auto &[key, table] : rows)
    if (const std::optional<Key> alias = key.DownloadAlias())
      aliased[*alias] = table;
  for (auto &[key, table] : aliased) {
    std::vector<std::string> &own = rows[key];
    own.insert(own.begin(), table.begin(), table.end());
  }

  REXBD_DEBUG("vfs patch '{}' prio {} ({} tables)", name, priority,
              rows.size());
  Insert({std::move(name), priority, 0, nullptr,
          std::make_shared<const DbRows>(std::move(rows))});
}

void FileSystem::Insert(Entry entry) {
  std::lock_guard lock(mutex_);
  revision_.fetch_add(1, std::memory_order_release);
  std::erase_if(mounts_, [&](const Entry &e) { return e.name == entry.name; });
  entry.seq = next_seq_++;
  mounts_.push_back(std::move(entry));
  std::stable_sort(mounts_.begin(), mounts_.end(),
                   [](const Entry &a, const Entry &b) {
                     if (a.priority != b.priority)
                       return a.priority > b.priority;
                     return a.seq > b.seq;
                   });
}

void FileSystem::SetDiscRoot(std::filesystem::path root) {
  std::lock_guard lock(mutex_);
  disc_root_ = std::move(root);
}

void FileSystem::Remove(std::string_view name) {
  std::lock_guard lock(mutex_);
  revision_.fetch_add(1, std::memory_order_release);
  if (std::erase_if(mounts_, [&](const Entry &e) { return e.name == name; }))
    REXBD_DEBUG("vfs unmount '{}'", name);
}

std::vector<FileSystem::Entry> FileSystem::Snapshot(Tier tier,
                                                    u64 *revision) const {
  std::lock_guard lock(mutex_);
  if (revision)
    *revision = revision_.load(std::memory_order_acquire);
  std::vector<Entry> entries;
  std::copy_if(mounts_.begin(), mounts_.end(), std::back_inserter(entries),
               [tier](const Entry &e) {
                 return (e.priority >= kPriorityEngine
                             ? Tier::Overlay
                             : Tier::Fallback) == tier;
               });
  return entries;
}

std::optional<StatResult> FileSystem::Stat(const Key &key, Tier tier) const {
  for (const auto &e : Snapshot(tier)) {
    if (e.patch) {
      if (!e.patch->contains(key))
        continue;
      auto hit = Read(key, tier);
      if (!hit)
        return std::nullopt;
      return StatResult{hit->mount, hit->kind, hit->bytes.size()};
    }
    if (auto size = e.mount->Stat(key))
      return StatResult{e.name, e.mount->Kind(), *size};
  }
  return std::nullopt;
}

std::optional<ReadResult> FileSystem::ReadUnpatched(const Key &key,
                                                    Tier tier) const {
  for (const auto &e : Snapshot(tier)) {
    if (!e.mount)
      continue;
    auto bytes = e.mount->Read(key);
    if (!bytes)
      continue;
    // Indexed but unreadable: keep walking, and the guest's own IO still
    // backstops us, so a broken overlay degrades to the shipped file.
    if (bytes->empty()) {
      REXBD_ERROR("vfs mount '{}' holds '{}' but produced nothing", e.name,
               key.str());
      continue;
    }
    return ReadResult{e.name, e.mount->Kind(), std::move(*bytes)};
  }
  return std::nullopt;
}

std::optional<ReadResult> FileSystem::ReadShipped(const Key &key) const {
  if (auto loose = ReadDisc(key))
    return loose;
  return ReadUnpatched(key, Tier::Fallback);
}

std::optional<ReadResult> FileSystem::ReadDisc(const Key &key) const {
  std::filesystem::path path;
  {
    std::lock_guard lock(mutex_);
    path = disc_root_;
  }
  if (path.empty())
    return std::nullopt;
  const std::string_view rel = key.str();
  for (size_t at = 0; at <= rel.size();) {
    const size_t sep = rel.find('\\', at);
    path /= rel.substr(at, sep == std::string_view::npos ? std::string_view::npos
                                                          : sep - at);
    if (sep == std::string_view::npos)
      break;
    at = sep + 1;
  }

  auto bytes = rex::platform::ReadHostFile(path);
  if (!bytes || bytes->empty())
    return std::nullopt;
  return ReadResult{"disc", MountKind::Loose, std::move(*bytes)};
}

std::optional<ReadResult> FileSystem::Base(const Key &key) const {
  std::optional<ReadResult> base = ReadUnpatched(key, Tier::Overlay);
  if (!base)
    base = ReadDisc(key);
  if (!base)
    base = ReadUnpatched(key, Tier::Fallback);
  return base;
}

std::optional<ReadResult> FileSystem::Read(const Key &key, Tier tier) const {
  // Only the patches above the first mount holding the key apply, outermost
  // first.
  u64 revision = 0;
  const std::vector<Entry> snapshot = Snapshot(tier, &revision);
  std::vector<const std::vector<std::string> *> patches;
  for (const auto &e : snapshot) {
    if (e.mount) {
      if (e.mount->Stat(key))
        break;
      continue;
    }
    if (const auto it = e.patch->find(key); it != e.patch->end())
      patches.push_back(&it->second);
  }
  if (patches.empty())
    return ReadUnpatched(key, tier);

  {
    std::lock_guard lock(composed_mutex_);
    const auto it = composed_.find(key);
    if (it != composed_.end() && it->second.revision == revision)
      return it->second.result;
  }

  std::optional<ReadResult> base =
      tier == Tier::Overlay ? Base(key) : ReadUnpatched(key, tier);
  if (!base) {
    REXBD_WARN("vfs '{}' is patched but nothing serves it", key.str());
    return std::nullopt;
  }

  const TableText table = TableText::Decode(base->bytes);
  std::unordered_set<std::string> present;
  for (const std::string_view row : table.Rows())
    present.insert(Fold(row));
  std::string text(table.Text());
  const std::string terminator(Terminator(text));
  text.resize(text.size() - terminator.size());
  if (!text.empty() && text.back() != '\n')
    text += "\r\n";

  size_t offered = 0;
  for (auto it = patches.rbegin(); it != patches.rend(); ++it) {
    for (const std::string &row : **it) {
      const std::string_view line = rex::string::Trim(std::string_view(row));
      if (!present.insert(Fold(line)).second)
        continue;
      text += line;
      text += "\r\n";
    }
    offered += (*it)->size();
  }
  text += terminator;
  base->bytes = table.Encode(text);
  REXBD_DEBUG("vfs '{}' from '{}' extended by {} patch(es), {} row(s)",
              key.str(), base->mount, patches.size(), offered);

  std::lock_guard lock(composed_mutex_);
  composed_[key] = Composed{revision, *base};
  return base;
}

void FileSystem::RebuildIndex() const {
  const u64 revision = revision_.load(std::memory_order_acquire);
  if (indexed_revision_ == revision)
    return;

  index_.clear();
  u64 snapshotRevision = 0;
  for (const auto tier : {Tier::Overlay, Tier::Fallback}) {
    for (const auto &entry : Snapshot(
             tier, tier == Tier::Overlay ? &snapshotRevision : nullptr)) {
      if (!entry.mount)
        continue;
      for (const auto &key : entry.mount->Keys()) {
        const std::string_view path = key.str();
        // Every separator splits one parent from one child name, and the tail
        // past the last one is the only child that is not itself a directory.
        for (size_t at = 0;;) {
          const auto sep = path.find('\\', at);
          const bool leaf = sep == std::string_view::npos;
          auto name = path.substr(at, leaf ? std::string_view::npos : sep - at);
          if (name.empty())
            break;

          auto &children = index_[at == 0 ? Key() : key.Slice(0, at - 1)];
          auto [it, inserted] = children.emplace(std::string(name), !leaf);
          if (!inserted && !leaf)
            it->second = true;
          if (leaf)
            break;
          at = sep + 1;
        }
      }
    }
  }
  indexed_revision_ = snapshotRevision;
  REXBD_DEBUG("vfs directory index: {} directories", index_.size());
}

std::vector<DirEntry> FileSystem::List(const Key &dir) const {
  std::lock_guard lock(index_mutex_);
  RebuildIndex();

  std::vector<DirEntry> entries;
  auto it = index_.find(dir);
  if (it == index_.end())
    return entries;

  entries.reserve(it->second.size());
  for (const auto &[name, is_dir] : it->second)
    entries.push_back({name, is_dir});
  return entries;
}

} // namespace bd::vfs
