/**
 * @file        filesystem/read_ahead.h
 * @brief       A file the title reads in order and slowly, read ahead of it on another thread
 *
 * @license     BSD 3-Clause License, as the rest of the SDK (LICENSE in the project root). Added on
 *              ElGuslml/rexglue-sdk (RECOMP.md, next-26).
 */

#pragma once

#include <array>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#include <rex/types.h>
#include <rex/utility.h>

namespace rex::filesystem {

/** A part of a file. */
struct FileRange {
  u64 begin = 0;
  u64 end = 0;
};

/**
 * Finds the streams in one open file's reads: a read that goes on where an earlier one ended, a
 * pause after it. An archive has several at once (the song, a video), with other reads between.
 * Reads one after another without a pause are a load, which the host's own read ahead serves. Not
 * safe to share between threads.
 */
class StreamTracker {
 public:
  using Clock = std::chrono::steady_clock;

  /** The least pause between two reads of a stream. */
  static constexpr std::chrono::milliseconds kPause{100};
  /** The pauses in a row that make a stream. */
  static constexpr u32 kPauses = 2;
  /** The title left the file alone for this long: a load is over. */
  static constexpr std::chrono::milliseconds kQuiet{200};
  /** The runs of that load: read this long before its end or less. */
  static constexpr std::chrono::milliseconds kRecent{2000};
  /** What is read of each of them then. */
  static constexpr u64 kTail = 256 * 1024;

  /** @param window The bytes to have ahead of a stream. */
  explicit StreamTracker(u64 window) : window_(window) {}

  /**
   * Notes a read that ended well.
   *
   * @param offset Where it began.
   * @param size The bytes it gave.
   * @param begin When it was asked for: a slow disk's own time is not a pause.
   * @param end When it was done.
   * @return What to read ahead now: a window, asked for again once half of it is used.
   */
  [[nodiscard]] std::optional<FileRange> OnRead(u64 offset, u64 size, Clock::time_point begin,
                                                Clock::time_point end);

  /**
   * What to read ahead once the title leaves the file alone: the next kTail of each run of the load
   * that ended. A stream's first blocks are read in the load, and the next one long after it, when
   * a hard disk has stopped: no pause has told the stream from the load yet.
   *
   * @param last When the file's last read was done.
   */
  [[nodiscard]] std::vector<FileRange> OnQuiet(Clock::time_point last);

 private:
  struct Run {
    u64 end = 0;
    u64 ahead = 0; /**< Where what was asked for ends. */
    u32 reads = 0;
    u32 pauses = 0;
    bool stream = false;
    Clock::time_point last;
  };

  u64 window_;
  std::array<Run, 8> runs_{};
};

/** An open file and its streams: the title's threads read it, ReadAhead's looks at it later. */
class StreamedFile : public NonCopyable {
 public:
  using Clock = StreamTracker::Clock;

  StreamedFile(std::filesystem::path path, u64 window)
      : path_(std::move(path)), tracker_(window) {}

  [[nodiscard]] const std::filesystem::path& GetPath() const { return path_; }

  /** StreamTracker::OnRead. */
  [[nodiscard]] std::optional<FileRange> OnRead(u64 offset, u64 size, Clock::time_point begin,
                                                Clock::time_point end);

  /** When the last read was done. */
  [[nodiscard]] Clock::time_point GetLastRead() const;

  /** StreamTracker::OnQuiet. */
  [[nodiscard]] std::vector<FileRange> OnQuiet();

 private:
  std::filesystem::path path_;
  mutable std::mutex mutex_;
  StreamTracker tracker_;
  Clock::time_point last_;
};

/**
 * Reads parts of host files on a thread of its own and drops the bytes: they stay in the host's
 * file cache, where the title's read finds them. The thread starts with the first read.
 */
class ReadAhead : public NonCopyable {
 public:
  explicit ReadAhead(u64 window) : window_(window) {}
  ~ReadAhead();

  [[nodiscard]] u64 GetWindow() const { return window_; }

  /** Notes a read of the title's that ended well (StreamTracker::OnRead). Returns at once. */
  void OnRead(const std::shared_ptr<StreamedFile>& file, u64 offset, u64 size,
              StreamTracker::Clock::time_point begin, StreamTracker::Clock::time_point end);

  /** Asks for a part of a file. Returns at once. */
  void Request(const std::filesystem::path& path, FileRange range);

  /** Waits until every file was left alone and everything asked for was read. For the tests. */
  void WaitIdle();

 private:
  struct Job {
    std::filesystem::path path;
    FileRange range;
  };

  void Run();
  void StartThread();
  /** Takes the files the title left alone; the time to look again at the others. */
  std::optional<StreamTracker::Clock::time_point> TakeQuiet();

  u64 window_;
  std::mutex mutex_;
  std::condition_variable wake_;
  std::condition_variable idle_;
  std::deque<Job> jobs_;
  std::vector<std::shared_ptr<StreamedFile>> read_; /**< Read since they were last left alone. */
  bool told_ = false;
  bool busy_ = false;
  bool stop_ = false;
  std::thread thread_;
};

}  // namespace rex::filesystem
