/**
 * @file        filesystem/read_ahead.cpp
 *
 * @license     BSD 3-Clause License, as the rest of the SDK (LICENSE in the project root). Added on
 *              ElGuslml/rexglue-sdk (RECOMP.md, next-26).
 */

#include "filesystem/read_ahead.h"

#include <algorithm>
#include <vector>

#include <rex/logging/log_category.h>
#include <rex/platform/thread.h>
#include <rex/string/text.h>

#include "filesystem/host_file.h"

namespace rex::filesystem {

namespace {

/** Small, so that a read of the title's waits for one of these at most. */
constexpr u64 kPiece = 256 * 1024;

}  // namespace

std::optional<FileRange> StreamTracker::OnRead(u64 offset, u64 size, Clock::time_point begin,
                                               Clock::time_point end) {
  if (window_ == 0 || size == 0) {
    return std::nullopt;
  }
  const auto found = std::ranges::find_if(
      runs_, [offset](const Run& run) { return run.end != 0 && run.end == offset; });
  if (found == runs_.end()) {
    *std::ranges::min_element(runs_, {}, &Run::last) = {
        .end = offset + size, .reads = 1, .last = end};
    return std::nullopt;
  }
  Run& run = *found;
  run.pauses = begin - run.last >= kPause ? run.pauses + 1 : 0;
  run.end += size;
  run.last = end;
  ++run.reads;
  // Once it was a stream it stays one: two of its reads together are a stream catching up.
  run.stream = run.stream || run.pauses >= kPauses;
  if (!run.stream || run.ahead >= run.end + window_ / 2) {
    return std::nullopt;
  }
  const FileRange range{std::max(run.ahead, run.end), run.end + window_};
  run.ahead = range.end;
  return range;
}

std::vector<FileRange> StreamTracker::OnQuiet(Clock::time_point last) {
  std::vector<FileRange> tails;
  if (window_ == 0) {
    return tails;
  }
  const u64 tail = std::min(kTail, window_);
  for (Run& run : runs_) {
    // One read alone says nothing of what comes after it.
    if (run.reads < 2 || last - run.last > kRecent || run.ahead >= run.end + tail) {
      continue;
    }
    tails.push_back({std::max(run.ahead, run.end), run.end + tail});
    run.ahead = run.end + tail;
  }
  return tails;
}

std::optional<FileRange> StreamedFile::OnRead(u64 offset, u64 size, Clock::time_point begin,
                                              Clock::time_point end) {
  std::scoped_lock lock(mutex_);
  last_ = end;
  return tracker_.OnRead(offset, size, begin, end);
}

StreamTracker::Clock::time_point StreamedFile::GetLastRead() const {
  std::scoped_lock lock(mutex_);
  return last_;
}

std::vector<FileRange> StreamedFile::OnQuiet() {
  std::scoped_lock lock(mutex_);
  return tracker_.OnQuiet(last_);
}

ReadAhead::~ReadAhead() {
  {
    std::scoped_lock lock(mutex_);
    stop_ = true;
  }
  wake_.notify_all();
  if (thread_.joinable()) {
    thread_.join();
  }
}

void ReadAhead::OnRead(const std::shared_ptr<StreamedFile>& file, u64 offset, u64 size,
                       StreamTracker::Clock::time_point begin,
                       StreamTracker::Clock::time_point end) {
  if (const auto range = file->OnRead(offset, size, begin, end)) {
    Request(file->GetPath(), *range);
  }
  std::scoped_lock lock(mutex_);
  if (stop_ || std::ranges::contains(read_, file)) {
    return;  // the thread looks at the file's last read when it wakes
  }
  read_.push_back(file);
  StartThread();
  wake_.notify_all();
}

void ReadAhead::Request(const std::filesystem::path& path, FileRange range) {
  std::scoped_lock lock(mutex_);
  if (stop_) {
    return;
  }
  jobs_.push_back({path, range});
  if (!told_) {
    told_ = true;
    REXFS_INFO(
        "reading '{}' ahead of the title, {} MB at a time (kernel.stream_read_ahead_mb)",
        string::PathToUTF8(path.filename()), window_ >> 20);
  }
  StartThread();
  wake_.notify_all();
}

void ReadAhead::StartThread() {
  if (!thread_.joinable()) {
    thread_ = std::thread([this] {
      platform::SetCurrentThreadName("File read ahead");
      Run();
    });
  }
}

std::optional<StreamTracker::Clock::time_point> ReadAhead::TakeQuiet() {
  const auto now = StreamTracker::Clock::now();
  std::optional<StreamTracker::Clock::time_point> next;
  std::erase_if(read_, [&](const std::shared_ptr<StreamedFile>& file) {
    const auto quiet = file->GetLastRead() + StreamTracker::kQuiet;
    if (quiet > now) {
      next = next ? std::min(*next, quiet) : quiet;
      return false;
    }
    for (const FileRange& tail : file->OnQuiet()) {
      jobs_.push_back({file->GetPath(), tail});
    }
    return true;
  });
  return next;
}

void ReadAhead::WaitIdle() {
  std::unique_lock lock(mutex_);
  idle_.wait(lock, [this] { return jobs_.empty() && read_.empty() && !busy_; });
}

void ReadAhead::Run() {
  std::vector<u8> piece(kPiece);
  std::unique_lock lock(mutex_);
  while (!stop_) {
    if (jobs_.empty()) {
      const auto next = TakeQuiet();
      if (!jobs_.empty()) {
        continue;
      }
      if (next) {
        wake_.wait_until(lock, *next);
      } else {
        idle_.notify_all();
        wake_.wait(lock);
      }
      continue;
    }
    const Job job = std::move(jobs_.front());
    jobs_.pop_front();
    busy_ = true;
    lock.unlock();
    // A handle of its own: the host runs one read at a time on the title's.
    if (auto file = HostFile::OpenExisting(job.path, Access::kReadAccess)) {
      for (u64 at = job.range.begin; at < job.range.end;) {
        const u64 size = std::min(kPiece, job.range.end - at);
        const auto read = (*file)->Read(at, std::span(piece).first(static_cast<size_t>(size)));
        if (!read || *read == 0) {
          break;  // past the file's end; an error is the title's to meet
        }
        at += *read;
        std::scoped_lock stop_lock(mutex_);
        if (stop_) {
          break;
        }
      }
    }
    lock.lock();
    busy_ = false;
  }
}

}  // namespace rex::filesystem
