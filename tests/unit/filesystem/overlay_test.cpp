/**
 * @file        tests/unit/filesystem/overlay_test.cpp
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include <algorithm>
#include <filesystem>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/filesystem/file_system_error.h>
#include <rex/filesystem/mount.h>

#include "rex_test.h"

#include "filesystem/fixture.h"
#include "fixture_dir.h"

namespace {

using rex::filesystem::Access;
using rex::filesystem::CodeOf;
using rex::filesystem::Disposition;
using rex::filesystem::FileSystemError;
using rex::filesystem::MountFlags;
using rex::filesystem::ProviderType;
using rex::filesystem::test::Fixture;
using rex::filesystem::test::ReadText;
using rex::filesystem::test::WriteHost;
using rex::test::GetFixtureFolder;

std::vector<std::string> Names(Fixture& fixture, std::string_view path) {
  auto list = fixture.GetFileSystem().List(path, "");
  REQUIRE(list);
  std::vector<std::string> names;
  while (auto entry = (*list)->Next()) {
    names.push_back(entry->name);
  }
  std::ranges::sort(names);
  return names;
}

}  // namespace

REX_TEST_CASE_METHOD(Fixture, "The first VFS overlay wins over the second and over the game",
                     "[filesystem][overlay]") {
  WriteHost(GetTemp() / "first" / "a.txt", "from first");
  WriteHost(GetTemp() / "second" / "a.txt", "from second");
  WriteHost(GetTemp() / "second" / "b.txt", "only second");
  REQUIRE(GetFileSystem().ConfigureStandardMounts(
      {.game_root = GetFixtureFolder() / "gdfx.iso",
       .provider = {},
       .vfs_overlays = {{GetTemp() / "first", {}}, {GetTemp() / "second", {}}},
       .vfs_write_overlay = {},
       .scratch_root = {},
       .update_root = {},
       .game_flags = MountFlags::kNone}));

  CHECK(ReadText(*Open("game:\\a.txt").file) == "from first");
  CHECK(ReadText(*Open("d:\\b.txt").file) == "only second");
  CHECK(ReadText(*Open("game:\\folder\\c.txt").file) == "charlie in folder\n");
  CHECK(Open("game:\\a.txt").file->GetInfo().size == 10);
}

REX_TEST_CASE_METHOD(Fixture, "A folder listing holds every source once", "[filesystem][overlay]") {
  WriteHost(GetTemp() / "first" / "a.txt", "from first");
  WriteHost(GetTemp() / "first" / "extra.txt", "extra");
  WriteHost(GetTemp() / "second" / "a.txt", "from second");
  WriteHost(GetTemp() / "second" / "folder" / "d.txt", "delta");
  REQUIRE(GetFileSystem().ConfigureStandardMounts(
      {.game_root = GetFixtureFolder() / "gdfx.iso",
       .provider = {},
       .vfs_overlays = {{GetTemp() / "first", {}}, {GetTemp() / "second", {}}},
       .vfs_write_overlay = {},
       .scratch_root = {},
       .update_root = {},
       .game_flags = MountFlags::kNone}));

  CHECK(Names(*this, "game:\\") ==
        std::vector<std::string>{"a.txt", "big.bin", "extra.txt", "folder"});
  CHECK(Names(*this, "game:\\folder") == std::vector<std::string>{"c.txt", "d.txt"});
}

REX_TEST_CASE_METHOD(Fixture, "A disc image is a VFS overlay over a game folder",
                     "[filesystem][overlay]") {
  WriteHost(GetTemp() / "game" / "own.txt", "own");
  WriteHost(GetTemp() / "game" / "a.txt", "game alpha");
  REQUIRE(GetFileSystem().ConfigureStandardMounts(
      {.game_root = GetTemp() / "game",
       .provider = {},
       .vfs_overlays = {{GetFixtureFolder() / "gdfx.iso", {}}},
       .vfs_write_overlay = {},
       .scratch_root = {},
       .update_root = {},
       .game_flags = MountFlags::kNone}));

  CHECK(ReadText(*Open("game:\\a.txt").file) == "alpha\n");
  CHECK(ReadText(*Open("game:\\own.txt").file) == "own");
  CHECK(ReadText(*Open("game:\\folder\\c.txt").file) == "charlie in folder\n");
  CHECK(Names(*this, "game:\\") ==
        std::vector<std::string>{"a.txt", "big.bin", "folder", "own.txt"});
}

REX_TEST_CASE_METHOD(Fixture,
                     "A VFS overlay over a writable game folder keeps writes in the game folder",
                     "[filesystem][overlay]") {
  WriteHost(GetTemp() / "game" / "a.txt", "game alpha");
  WriteHost(GetTemp() / "overlay" / "b.txt", "overlay bravo");
  REQUIRE(GetFileSystem().ConfigureStandardMounts({.game_root = GetTemp() / "game",
                                                   .provider = {},
                                                   .vfs_overlays = {{GetTemp() / "overlay", {}}},
                                                   .vfs_write_overlay = {},
                                                   .scratch_root = {},
                                                   .update_root = {},
                                                   .game_flags = MountFlags::kWritable}));
  {
    auto created = Open("game:\\new.txt",
                        {.disposition = Disposition::kCreate, .access = Access::kWriteAccess});
    const std::string text = "created";
    REQUIRE(created.file->Write({reinterpret_cast<const rex::u8*>(text.data()), text.size()}, 0));
  }
  CHECK(std::filesystem::exists(GetTemp() / "game" / "new.txt"));
  CHECK_FALSE(std::filesystem::exists(GetTemp() / "overlay" / "new.txt"));
  CHECK(ReadText(*Open("game:\\new.txt").file) == "created");
  CHECK(Names(*this, "game:\\") == std::vector<std::string>{"a.txt", "b.txt", "new.txt"});
}

REX_TEST_CASE_METHOD(
    Fixture, "Deleting a file that a VFS overlay holds hides it until the mount is made again",
    "[filesystem][overlay]") {
  WriteHost(GetTemp() / "game" / "a.txt", "game alpha");
  WriteHost(GetTemp() / "overlay" / "b.txt", "overlay bravo");
  const rex::filesystem::StandardMounts mounts{.game_root = GetTemp() / "game",
                                               .provider = {},
                                               .vfs_overlays = {{GetTemp() / "overlay", {}}},
                                               .vfs_write_overlay = {},
                                               .scratch_root = {},
                                               .update_root = {},
                                               .game_flags = MountFlags::kWritable};
  REQUIRE(GetFileSystem().ConfigureStandardMounts(mounts));

  REQUIRE(GetFileSystem().Remove("game:\\b.txt"));
  auto missing = GetFileSystem().Open("game:\\b.txt", {});
  REQUIRE_FALSE(missing);
  CHECK(CodeOf(missing.error()) == FileSystemError::kNotFound);
  CHECK(Names(*this, "game:\\") == std::vector<std::string>{"a.txt"});
  CHECK(std::filesystem::exists(GetTemp() / "overlay" / "b.txt"));

  REQUIRE(GetFileSystem().ConfigureStandardMounts(mounts));
  CHECK(ReadText(*Open("game:\\b.txt").file) == "overlay bravo");
}

REX_TEST_CASE_METHOD(Fixture, "A file added to a VFS overlay folder after the mount is not found",
                     "[filesystem][overlay]") {
  WriteHost(GetTemp() / "game" / "a.txt", "game alpha");
  std::filesystem::create_directories(GetTemp() / "overlay");
  REQUIRE(GetFileSystem().ConfigureStandardMounts({.game_root = GetTemp() / "game",
                                                   .provider = {},
                                                   .vfs_overlays = {{GetTemp() / "overlay", {}}},
                                                   .vfs_write_overlay = {},
                                                   .scratch_root = {},
                                                   .update_root = {},
                                                   .game_flags = MountFlags::kNone}));

  WriteHost(GetTemp() / "overlay" / "late.txt", "late");
  WriteHost(GetTemp() / "game" / "late_game.txt", "late game");
  auto missing = GetFileSystem().Open("game:\\late.txt", {});
  REQUIRE_FALSE(missing);
  CHECK(CodeOf(missing.error()) == FileSystemError::kNotFound);
  CHECK(ReadText(*Open("game:\\late_game.txt").file) == "late game");
}

REX_TEST_CASE_METHOD(Fixture, "A missing VFS overlay folder fails the mount with kNotFound",
                     "[filesystem][overlay]") {
  std::filesystem::create_directories(GetTemp() / "game");
  auto configured =
      GetFileSystem().ConfigureStandardMounts({.game_root = GetTemp() / "game",
                                               .provider = {},
                                               .vfs_overlays = {{GetTemp() / "missing", {}}},
                                               .vfs_write_overlay = {},
                                               .scratch_root = {},
                                               .update_root = {},
                                               .game_flags = MountFlags::kNone});
  REQUIRE_FALSE(configured);
  CHECK(CodeOf(configured.error()) == FileSystemError::kNotFound);
  CHECK(GetFileSystem().GetMounts().empty());
}

REX_TEST_CASE_METHOD(Fixture, "A VFS overlay applies to a mount made with Mount",
                     "[filesystem][overlay]") {
  WriteHost(GetTemp() / "base" / "a.txt", "base alpha");
  WriteHost(GetTemp() / "overlay" / "a.txt", "overlay alpha");
  REQUIRE(GetFileSystem().Mount({"\\Device\\Custom",
                                 ProviderType::kHostDirectory,
                                 GetTemp() / "base",
                                 MountFlags::kNone,
                                 {},
                                 nullptr,
                                 {{GetTemp() / "overlay", nullptr}},
                                 {}}));
  CHECK(ReadText(*Open("\\Device\\Custom\\a.txt").file) == "overlay alpha");
  CHECK(GetFileSystem().GetMounts()[0].vfs_overlays.size() == 1);
}

REX_TEST_CASE_METHOD(Fixture, "A lookup after AddVFSOverlay finds the files of the new overlay",
                     "[filesystem][overlay]") {
  WriteHost(GetTemp() / "game" / "a.txt", "game alpha");
  WriteHost(GetTemp() / "first" / "a.txt", "first alpha");
  WriteHost(GetTemp() / "second" / "a.txt", "second alpha");
  WriteHost(GetTemp() / "second" / "extra.txt", "extra");
  REQUIRE(GetFileSystem().ConfigureStandardMounts({.game_root = GetTemp() / "game",
                                                   .provider = {},
                                                   .vfs_overlays = {{GetTemp() / "first", {}}},
                                                   .vfs_write_overlay = {},
                                                   .scratch_root = {},
                                                   .update_root = {},
                                                   .game_flags = MountFlags::kNone}));
  auto missing = GetFileSystem().Open("game:\\extra.txt", {});
  REQUIRE_FALSE(missing);
  CHECK(CodeOf(missing.error()) == FileSystemError::kNotFound);

  REQUIRE(GetFileSystem().AddVFSOverlay("game:", {GetTemp() / "second", nullptr}));
  CHECK(ReadText(*Open("game:\\extra.txt").file) == "extra");
  CHECK(ReadText(*Open("game:\\a.txt").file) == "second alpha");
  CHECK(Names(*this, "game:\\") == std::vector<std::string>{"a.txt", "extra.txt"});

  auto no_mount = GetFileSystem().AddVFSOverlay("\\Device\\None", {GetTemp() / "second", nullptr});
  REQUIRE_FALSE(no_mount);
  CHECK(CodeOf(no_mount.error()) == FileSystemError::kNoMount);
  auto not_found = GetFileSystem().AddVFSOverlay("game:", {GetTemp() / "none", nullptr});
  REQUIRE_FALSE(not_found);
  CHECK(CodeOf(not_found.error()) == FileSystemError::kNotFound);
  CHECK(Names(*this, "game:\\") == std::vector<std::string>{"a.txt", "extra.txt"});
}

REX_TEST_CASE_METHOD(Fixture, "RemoveVFSOverlay serves a file from the layer below again",
                     "[filesystem][overlay]") {
  WriteHost(GetTemp() / "game" / "a.txt", "game alpha");
  WriteHost(GetTemp() / "overlay" / "a.txt", "overlay alpha");
  WriteHost(GetTemp() / "overlay" / "only.txt", "only overlay");
  REQUIRE(GetFileSystem().ConfigureStandardMounts({.game_root = GetTemp() / "game",
                                                   .provider = {},
                                                   .vfs_overlays = {{GetTemp() / "overlay", {}}},
                                                   .vfs_write_overlay = {},
                                                   .scratch_root = {},
                                                   .update_root = {},
                                                   .game_flags = MountFlags::kNone}));
  CHECK(ReadText(*Open("game:\\a.txt").file) == "overlay alpha");

  REQUIRE(GetFileSystem().RemoveVFSOverlay("game:", {GetTemp() / "overlay", nullptr}));
  CHECK(ReadText(*Open("game:\\a.txt").file) == "game alpha");
  CHECK(Names(*this, "game:\\") == std::vector<std::string>{"a.txt"});
  CHECK(GetFileSystem().GetMounts()[0].vfs_overlays.empty());

  auto again = GetFileSystem().RemoveVFSOverlay("game:", {GetTemp() / "overlay", nullptr});
  REQUIRE_FALSE(again);
  CHECK(CodeOf(again.error()) == FileSystemError::kNotFound);
}

REX_TEST_CASE_METHOD(Fixture,
                     "An open file keeps reading its layer after the VFS overlay is removed",
                     "[filesystem][overlay]") {
  WriteHost(GetTemp() / "game" / "a.txt", "game alpha");
  const auto image = GetFixtureFolder() / "gdfx.iso";
  REQUIRE(GetFileSystem().ConfigureStandardMounts({.game_root = GetTemp() / "game",
                                                   .provider = {},
                                                   .vfs_overlays = {{image, {}}},
                                                   .vfs_write_overlay = {},
                                                   .scratch_root = {},
                                                   .update_root = {},
                                                   .game_flags = MountFlags::kNone}));
  auto shared = Open("game:\\a.txt");
  auto only = Open("game:\\folder\\c.txt");

  REQUIRE(GetFileSystem().RemoveVFSOverlay("game:", {image, nullptr}));
  std::vector<rex::u8> bytes(6);
  auto read = shared.file->Read(bytes, 0);
  REQUIRE(read);
  CHECK(std::string(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(*read)) ==
        "alpha\n");
  std::vector<rex::u8> only_bytes(32);
  auto only_read = only.file->Read(only_bytes, 0);
  REQUIRE(only_read);
  CHECK(*only_read == 18);
  CHECK(ReadText(*Open("game:\\a.txt").file) == "game alpha");
  auto gone = GetFileSystem().Open("game:\\folder\\c.txt", {});
  REQUIRE_FALSE(gone);
}

REX_TEST_CASE_METHOD(
    Fixture, "A file added to a VFS overlay folder is found after the overlay is added again",
    "[filesystem][overlay]") {
  WriteHost(GetTemp() / "game" / "a.txt", "game alpha");
  std::filesystem::create_directories(GetTemp() / "overlay");
  REQUIRE(GetFileSystem().ConfigureStandardMounts({.game_root = GetTemp() / "game",
                                                   .provider = {},
                                                   .vfs_overlays = {{GetTemp() / "overlay", {}}},
                                                   .vfs_write_overlay = {},
                                                   .scratch_root = {},
                                                   .update_root = {},
                                                   .game_flags = MountFlags::kNone}));
  WriteHost(GetTemp() / "overlay" / "late.txt", "late");
  REQUIRE_FALSE(GetFileSystem().Open("game:\\late.txt", {}));

  REQUIRE(GetFileSystem().RemoveVFSOverlay("game:", {GetTemp() / "overlay", nullptr}));
  REQUIRE_FALSE(GetFileSystem().Open("game:\\late.txt", {}));
  REQUIRE(GetFileSystem().AddVFSOverlay("game:", {GetTemp() / "overlay", nullptr}));
  CHECK(ReadText(*Open("game:\\late.txt").file) == "late");
}

namespace {

/** A program's own files laid over the game, which gains some while it is mounted. */
class GrowingProvider final : public rex::filesystem::IFileSystemProvider {
 public:
  void Add(const std::string& path, const std::string& text) { files_[path] = text; }

  [[nodiscard]] rex::Result<rex::filesystem::FileStat> Stat(std::string_view path) override {
    rex::filesystem::FileStat info;
    info.name = std::string(path.substr(path.find_last_of('\\') + 1));
    const auto file = files_.find(std::string(path));
    if (file != files_.end()) {
      info.attributes = rex::filesystem::FileAttributes::kNormal;
      info.size = file->second.size();
      return info;
    }
    for (const auto& [name, text] : files_) {
      if (path.empty() || name.starts_with(std::string(path) + "\\")) {
        info.attributes = rex::filesystem::FileAttributes::kDirectory;
        return info;
      }
    }
    return rex::Err<rex::filesystem::FileStat>(
        rex::filesystem::BuildError(FileSystemError::kNotFound, "no such file"));
  }

  [[nodiscard]] rex::Result<std::vector<rex::filesystem::FileStat>> List(
      std::string_view path) override {
    std::vector<rex::filesystem::FileStat> found;
    std::vector<std::string> names;
    const std::string prefix = path.empty() ? std::string() : std::string(path) + "\\";
    for (const auto& [name, text] : files_) {
      if (!name.starts_with(prefix)) {
        continue;
      }
      const std::string child = name.substr(0, name.find('\\', prefix.size()));
      if (std::ranges::find(names, child) == names.end()) {
        names.push_back(child);
        REX_TRY(rex::filesystem::FileStat info, Stat(child));
        found.push_back(info);
      }
    }
    return found;
  }

  [[nodiscard]] rex::Result<std::unique_ptr<rex::filesystem::IFileReader>> Open(
      std::string_view path) override {
    return std::unique_ptr<rex::filesystem::IFileReader>(
        std::make_unique<Reader>(files_.at(std::string(path))));
  }

 private:
  class Reader final : public rex::filesystem::IFileReader {
   public:
    explicit Reader(std::string text) : text_(std::move(text)) {}

    [[nodiscard]] rex::u64 GetSize() const override { return text_.size(); }

    [[nodiscard]] rex::Result<size_t> Read(std::span<rex::u8> buffer, rex::u64 offset) override {
      const size_t count = std::min<size_t>(buffer.size(), text_.size() - size_t(offset));
      std::copy_n(text_.begin() + static_cast<std::ptrdiff_t>(offset), count, buffer.begin());
      return count;
    }

   private:
    std::string text_;
  };

  std::map<std::string, std::string> files_;
};

}  // namespace

// A song downloaded while the game runs: asked for before it is there, then added to a provider that
// lies between another overlay and the game.
REX_TEST_CASE_METHOD(Fixture, "A file that a provider overlay gains after the mount is found",
                     "[filesystem][overlay]") {
  WriteHost(GetTemp() / "game" / "data" / "songs" / "disc.pak", "disc");
  WriteHost(GetTemp() / "game" / "data" / "music" / "disc.fsb", "disc music");
  WriteHost(GetTemp() / "mods" / "data" / "songs" / "mod.pak", "mod");
  auto library = std::make_shared<GrowingProvider>();
  library->Add("data\\songs\\first.pak", "first");
  REQUIRE(GetFileSystem().ConfigureStandardMounts(
      {.game_root = GetTemp() / "game",
       .provider = {},
       .vfs_overlays = {{GetTemp() / "mods", {}}, {{}, library}},
       .vfs_write_overlay = {},
       .scratch_root = {},
       .update_root = {},
       .game_flags = MountFlags::kNone}));
  CHECK(ReadText(*Open("game:\\data\\songs\\first.pak").file) == "first");
  auto missing = GetFileSystem().Open("game:\\data\\songs\\late.pak", {});
  REQUIRE_FALSE(missing);
  CHECK(CodeOf(missing.error()) == FileSystemError::kNotFound);

  library->Add("data\\songs\\late.pak", "late");
  library->Add("data\\music\\late.fsb", "late music");  // a folder the provider did not have
  library->Add("data\\new\\late.txt", "late text");     // a folder nobody had
  CHECK(ReadText(*Open("game:\\data\\songs\\late.pak").file) == "late");
  CHECK(ReadText(*Open("game:\\data\\songs\\late.pak").file) == "late");
  CHECK(ReadText(*Open("game:\\data\\music\\late.fsb").file) == "late music");
  CHECK(ReadText(*Open("game:\\data\\new\\late.txt").file) == "late text");
  CHECK(ReadText(*Open("game:\\data\\songs\\disc.pak").file) == "disc");
  CHECK_FALSE(GetFileSystem().Open("game:\\data\\songs\\never.pak", {}));
}

// The game looks for a song's music in its folder (FindFirstFile with the file's name) and opens it only then.
REX_TEST_CASE_METHOD(Fixture, "A search by name finds a file that a provider overlay gained",
                     "[filesystem][overlay]") {
  WriteHost(GetTemp() / "game" / "data" / "music" / "disc.fsb", "disc music");
  auto library = std::make_shared<GrowingProvider>();
  library->Add("data\\songs\\first.pak", "first");
  REQUIRE(GetFileSystem().ConfigureStandardMounts({.game_root = GetTemp() / "game",
                                                   .provider = {},
                                                   .vfs_overlays = {{{}, library}},
                                                   .vfs_write_overlay = {},
                                                   .scratch_root = {},
                                                   .update_root = {},
                                                   .game_flags = MountFlags::kNone}));
  const auto search = [this](std::string_view pattern) {
    std::vector<std::string> names;
    auto folder = GetFileSystem().Open("game:\\data\\music", {});
    REQUIRE(folder);
    auto listing = folder->file->List(pattern);
    REQUIRE(listing);
    while (const auto entry = (*listing)->Next()) names.push_back(entry->name);
    return names;
  };
  CHECK(search("late_1.fsb").empty());
  library->Add("data\\music\\late_1.fsb", "late music");
  CHECK(search("late_1.fsb") == std::vector<std::string>{"late_1.fsb"});
  CHECK(search("disc.fsb") == std::vector<std::string>{"disc.fsb"});
  CHECK(search("never.fsb").empty());
  CHECK(search("late*").size() == 1);
  CHECK(ReadText(*Open("game:\\data\\music\\late_1.fsb").file) == "late music");
}
