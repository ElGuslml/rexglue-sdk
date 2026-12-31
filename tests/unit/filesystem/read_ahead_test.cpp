/**
 * @file        tests/unit/filesystem/read_ahead_test.cpp
 *
 * @license     BSD 3-Clause License, as the rest of the SDK (LICENSE in the project root). Added on
 *              ElGuslml/rexglue-sdk (RECOMP.md, next-26).
 */

#include <chrono>
#include <memory>
#include <optional>
#include <string>

#include "rex_test.h"

#include "filesystem/fixture.h"
#include "filesystem/read_ahead.h"

namespace {

using namespace std::chrono_literals;

using rex::u64;
using rex::filesystem::FileRange;
using rex::filesystem::ReadAhead;
using rex::filesystem::StreamedFile;
using rex::filesystem::StreamTracker;
using rex::filesystem::test::TempFolder;
using rex::filesystem::test::WriteHost;

constexpr u64 kBlock = 64 * 1024;
constexpr u64 kWindow = 16 * kBlock;

/** Reads of one block, each `gap` after the one before and `took` long. */
struct Reader {
  StreamTracker tracker{kWindow};
  StreamTracker::Clock::time_point now{1h};

  std::optional<FileRange> Read(u64 block, std::chrono::milliseconds gap,
                                std::chrono::milliseconds took = 0ms) {
    const auto begin = now + gap;
    now = begin + took;
    return tracker.OnRead(block * kBlock, kBlock, begin, now);
  }
};

}  // namespace

TEST_CASE("A stream is found at its second pause and kept a window ahead", "[filesystem]") {
  Reader reader;
  CHECK_FALSE(reader.Read(100, 0ms));
  CHECK_FALSE(reader.Read(101, 1600ms));
  const auto first = reader.Read(102, 1600ms);
  REQUIRE(first);
  CHECK(first->begin == 103 * kBlock);
  CHECK(first->end == 103 * kBlock + kWindow);
  // Nothing until half of the window is used, then from where the last one ended.
  u64 block = 103;
  std::optional<FileRange> next;
  while (!(next = reader.Read(block, 1600ms))) {
    REQUIRE(++block < 120);
  }
  CHECK(block == 103 + 8);
  CHECK(next->begin == first->end);
  CHECK(next->end == (block + 1) * kBlock + kWindow);
}

TEST_CASE("A stream is found with other reads between its own", "[filesystem]") {
  Reader reader;
  CHECK_FALSE(reader.Read(100, 0ms));
  CHECK_FALSE(reader.Read(5000, 500ms));
  CHECK_FALSE(reader.Read(101, 500ms));
  CHECK_FALSE(reader.Read(9000, 500ms));
  CHECK(reader.Read(102, 500ms));
}

TEST_CASE("A load is not a stream", "[filesystem]") {
  Reader reader;
  // One after another, also when the disk itself takes longer than a pause.
  for (u64 block = 0; block < 64; ++block) {
    CHECK_FALSE(reader.Read(block, 1ms, block % 8 ? 1ms : 150ms));
  }
  // Reads all over the file, with pauses.
  for (u64 i = 0; i < 64; ++i) {
    CHECK_FALSE(reader.Read(1000 + i * 7, 500ms));
  }
}

TEST_CASE("The end of a load reads the next part of its runs ahead", "[filesystem]") {
  constexpr u64 kTail = StreamTracker::kTail;
  Reader reader;
  // An old run and a read alone are not the load's.
  reader.Read(500, 0ms);
  reader.Read(501, 1ms);
  reader.Read(700, 3000ms);
  // Two streams' first blocks, in the load.
  for (u64 block = 0; block < 4; ++block) {
    CHECK_FALSE(reader.Read(100 + block, 1ms));
    CHECK_FALSE(reader.Read(300 + block, 1ms));
  }
  const auto tails = reader.tracker.OnQuiet(reader.now);
  REQUIRE(tails.size() == 2);
  for (const FileRange& tail : tails) {
    CHECK((tail.begin == 104 * kBlock || tail.begin == 304 * kBlock));
    CHECK(tail.end == tail.begin + kTail);
  }
  CHECK(tails[0].begin != tails[1].begin);
  CHECK(reader.tracker.OnQuiet(reader.now).empty());
  // The first pause only moves the part on; at the second it is a stream, read from the part's end.
  CHECK_FALSE(reader.Read(104, 12000ms));
  const auto moved = reader.tracker.OnQuiet(reader.now);
  REQUIRE(moved.size() == 1);
  CHECK(moved[0].begin == 104 * kBlock + kTail);
  CHECK(moved[0].end == 105 * kBlock + kTail);
  const auto stream = reader.Read(105, 1600ms);
  REQUIRE(stream);
  CHECK(stream->begin == moved[0].end);
  CHECK(stream->end == 106 * kBlock + kWindow);
}

TEST_CASE("Without a window nothing is read ahead", "[filesystem]") {
  StreamTracker tracker(0);
  const auto start = StreamTracker::Clock::time_point{1h};
  for (u64 block = 0; block < 8; ++block) {
    const auto at = start + block * 1s;
    CHECK_FALSE(tracker.OnRead(block * kBlock, kBlock, at, at));
    CHECK(tracker.OnQuiet(at).empty());
  }
}

TEST_CASE("Reading ahead ends at the file's end and passes over a missing file", "[filesystem]") {
  TempFolder folder;
  WriteHost(folder.path / "song.bin", std::string(300 * 1024, 'x'));
  ReadAhead ahead(kWindow);
  ahead.Request(folder.path / "none.bin", {0, kWindow});
  ahead.Request(folder.path / "song.bin", {kBlock, kBlock + kWindow});
  ahead.WaitIdle();
  ahead.Request(folder.path / "song.bin", {0, u64{1} << 40});  // left waiting for the destructor
}

TEST_CASE("A file left alone is looked at once, also after the title closed it", "[filesystem]") {
  TempFolder folder;
  WriteHost(folder.path / "song.bin", std::string(1024 * 1024, 'x'));
  ReadAhead ahead(kWindow);
  auto file = std::make_shared<StreamedFile>(folder.path / "song.bin", kWindow);
  for (u64 block = 0; block < 3; ++block) {
    const auto now = StreamTracker::Clock::now();
    ahead.OnRead(file, block * kBlock, kBlock, now, now);
  }
  const std::weak_ptr<StreamedFile> closed = file;
  file.reset();
  ahead.WaitIdle();
  CHECK(closed.expired());
}
