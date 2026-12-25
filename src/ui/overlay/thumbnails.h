/**
 * @file        ui/overlay/thumbnails.h
 * @brief       Small pictures of image files for the SDK's dialogs, decoded off the UI thread
 *              (internal)
 *
 * @license     BSD 3-Clause License, as the rest of the SDK (LICENSE in the project root). Added on
 *              the feat/player-slots branch of ElGuslml/rexglue-sdk (RECOMP.md).
 */

#pragma once

#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <imgui.h>

#include <rex/types.h>

namespace rex::ui {

/**
 * Images shown small, such as a list with a picture on each row: each file is read once, on a
 * thread of its own, the last one asked for first (what shows now), and shrunk. UI thread.
 */
class Thumbnails {
 public:
  Thumbnails() = default;
  ~Thumbnails();

  Thumbnails(const Thumbnails&) = delete;
  Thumbnails& operator=(const Thumbnails&) = delete;

  /**
   * An image as an ImGui texture. The first call for a file asks for it.
   *
   * @param path UTF-8 path of a PNG, JPEG, BMP or TGA file, empty for none.
   * @return Null while it is read, and for a file that cannot be.
   */
  ImTextureData* Get(const std::string& path);

 private:
  struct Decoded {
    std::string path;
    i32 width = 0;
    i32 height = 0;
    std::vector<u8> rgba;
  };

  void Work();
  static Decoded Read(const std::string& path);

  /** UI thread: the files asked for, null until read. */
  std::map<std::string, std::unique_ptr<ImTextureData>> textures_;

  std::mutex mutex_;
  std::condition_variable wake_;
  std::vector<std::string> wanted_;
  std::vector<Decoded> ready_;
  bool stop_ = false;
  std::thread worker_;
};

}  // namespace rex::ui
