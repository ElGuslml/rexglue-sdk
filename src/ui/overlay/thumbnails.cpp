/**
 * @file        ui/overlay/thumbnails.cpp
 * @brief       Small pictures of image files (see ui/overlay/thumbnails.h)
 *
 * @license     BSD 3-Clause License, as the rest of the SDK (LICENSE in the project root). Added on
 *              the feat/player-slots branch of ElGuslml/rexglue-sdk (RECOMP.md).
 */

#include "ui/overlay/thumbnails.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <utility>

#include <imgui_internal.h>

#include "ui/overlay/image_decode.h"

namespace rex::ui {
namespace {

/** The most lines a picture keeps: twice what a row shows at 4K. */
constexpr i32 kMaxHeight = 160;

}  // namespace

Thumbnails::~Thumbnails() {
  {
    std::lock_guard lock(mutex_);
    stop_ = true;
  }
  wake_.notify_all();
  if (worker_.joinable()) {
    worker_.join();
  }
  if (ImGui::GetCurrentContext()) {
    for (auto& [path, texture] : textures_) {
      if (texture) {
        ImGui::UnregisterUserTexture(texture.get());
      }
    }
  }
}

ImTextureData* Thumbnails::Get(const std::string& path) {
  if (path.empty()) {
    return nullptr;
  }
  std::vector<Decoded> ready;
  {
    std::lock_guard lock(mutex_);
    ready.swap(ready_);
  }
  for (Decoded& image : ready) {
    auto texture = std::make_unique<ImTextureData>();
    texture->Create(ImTextureFormat_RGBA32, image.width, image.height);
    std::memcpy(texture->GetPixels(), image.rgba.data(), image.rgba.size());
    texture->UseColors = true;
    ImGui::RegisterUserTexture(texture.get());
    textures_[image.path] = std::move(texture);
  }
  const auto [found, asked] = textures_.try_emplace(path);
  if (asked) {
    {
      std::lock_guard lock(mutex_);
      wanted_.push_back(path);
    }
    if (!worker_.joinable()) {
      worker_ = std::thread([this] { Work(); });
    }
    wake_.notify_one();
  }
  return found->second.get();
}

void Thumbnails::Work() {
  std::unique_lock lock(mutex_);
  for (;;) {
    wake_.wait(lock, [this] { return stop_ || !wanted_.empty(); });
    if (stop_) {
      return;
    }
    const std::string path = std::move(wanted_.back());
    wanted_.pop_back();
    lock.unlock();
    Decoded image = Read(path);
    lock.lock();
    if (!image.rgba.empty()) {
      ready_.push_back(std::move(image));
    }
  }
}

Thumbnails::Decoded Thumbnails::Read(const std::string& path) {
  Decoded out;
  out.path = path;
#ifdef _WIN32
  std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
#else
  std::ifstream file(std::filesystem::path(path), std::ios::binary);  // UTF-8 already
#endif
  const std::vector<u8> bytes((std::istreambuf_iterator<char>(file)),
                              std::istreambuf_iterator<char>());
  int width = 0;
  int height = 0;
  std::vector<u8> rgba =
      bytes.empty() ? std::vector<u8>() : DecodeImageRGBA(bytes.data(), bytes.size(), width, height);
  if (rgba.empty() || width <= 0 || height <= 0) {
    return out;
  }
  // Shrunk by whole pixels, each the mean of the square it stands for.
  const i32 step = std::max(1, (height + kMaxHeight - 1) / kMaxHeight);
  out.width = std::max(1, width / step);
  out.height = std::max(1, height / step);
  if (step == 1) {
    out.rgba = std::move(rgba);
    return out;
  }
  out.rgba.resize(static_cast<size_t>(out.width) * out.height * 4);
  for (i32 y = 0; y < out.height; ++y) {
    for (i32 x = 0; x < out.width; ++x) {
      u32 sum[4] = {};
      u32 count = 0;
      for (i32 sy = y * step; sy < std::min(height, (y + 1) * step); ++sy) {
        for (i32 sx = x * step; sx < std::min(width, (x + 1) * step); ++sx) {
          const u8* pixel = &rgba[(static_cast<size_t>(sy) * width + sx) * 4];
          for (size_t c = 0; c < 4; ++c) {
            sum[c] += pixel[c];
          }
          ++count;
        }
      }
      u8* to = &out.rgba[(static_cast<size_t>(y) * out.width + x) * 4];
      for (size_t c = 0; c < 4; ++c) {
        to[c] = static_cast<u8>(sum[c] / std::max(1u, count));
      }
    }
  }
  return out;
}

}  // namespace rex::ui
