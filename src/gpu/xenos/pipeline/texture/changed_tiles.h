/**
 * @file        gpu/xenos/pipeline/texture/changed_tiles.h
 *
 * @brief       Which 32x32 tiles of a big texture were written since it was last loaded. A 2D tiled texture of 4
 *              bytes a texel keeps each such tile whole in one 4 KB page, so the pages a write touched name the
 *              tiles, and only those have to be loaded again.
 */

#pragma once

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace rex::gpu {

inline constexpr std::uint32_t kChangedTileSize = 32;

/** The tiles a resolve writes in a 2D tiled destination of 4 bytes a texel. Not valid: all of its range may be. */
struct ResolvedTiles {
  bool valid = false;
  std::uint32_t first_page = 0;   // of the destination's tile 0, 0
  std::uint32_t pitch_tiles = 0;
  std::uint32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // in tiles, the ends excluded
};

struct TileRect {
  std::uint32_t x, y, width, height;  // in tiles
  bool operator==(const TileRect&) const = default;
};

/** A part of one mip level. */
struct LevelRect {
  std::uint32_t level;
  TileRect rect;
};

/** Not synchronized: the texture cache uses it under the shared memory's lock. */
class ChangedTiles {
 public:
  static constexpr std::size_t kMaxRects = 64;

  /** `columns` of the `pitch` tiles of a row are the texture's own. */
  ChangedTiles(std::uint32_t first_page, std::uint32_t pitch, std::uint32_t columns, std::uint32_t rows)
      : first_page_(first_page), pitch_(pitch), columns_(columns), rows_(rows),
        bits_((std::size_t(pitch) * rows + 63) / 64) {}

  std::uint32_t tile_count() const { return columns_ * rows_; }
  TileRect whole() const { return {0, 0, columns_, rows_}; }
  void MarkAll() { all_ = true; }

  /** The pages from `first` to `last`, the last included. */
  void MarkPages(std::uint32_t first, std::uint32_t last) {
    const std::uint32_t end = first_page_ + pitch_ * rows_;
    if (all_ || last < first_page_ || first >= end || last < first) {
      return;
    }
    first = std::max(first, first_page_) - first_page_;
    last = std::min(last, end - 1) - first_page_;
    if (!first && last == pitch_ * rows_ - 1) {
      all_ = true;
      return;
    }
    for (std::uint32_t page = first; page <= last;) {
      if (!(page & 63) && last - page >= 63) {
        bits_[page >> 6] = ~std::uint64_t(0);
        page += 64;
      } else {
        bits_[page >> 6] |= std::uint64_t(1) << (page & 63);
        ++page;
      }
    }
  }
  void MarkTiles(const ResolvedTiles& tiles) {
    if (all_ || tiles.x1 <= tiles.x0) {
      return;
    }
    for (std::uint32_t y = tiles.y0; y < tiles.y1; ++y) {
      const std::uint32_t row = tiles.first_page + y * tiles.pitch_tiles;
      MarkPages(row + tiles.x0, row + tiles.x1 - 1);
    }
  }

  /** Takes what changed and forgets it. False: load the whole. True: load `rects`, which may be none. */
  bool Take(std::vector<TileRect>& rects) {
    rects.clear();
    const bool all = all_;
    if (!all) {
      Collect(rects);
    }
    all_ = false;
    std::fill(bits_.begin(), bits_.end(), 0);
    return !all;
  }

 private:
  bool Changed(std::uint32_t x, std::uint32_t y) const {
    const std::uint32_t page = y * pitch_ + x;
    return bits_[page >> 6] >> (page & 63) & 1;
  }
  void Collect(std::vector<TileRect>& rects) const {
    std::uint32_t left = columns_, right = 0, top = rows_, bottom = 0;
    std::size_t open = 0;  // the rects before this one ended above the last row
    bool many = false;
    for (std::uint32_t y = 0; y < rows_; ++y) {
      const std::size_t row_first = rects.size();
      std::size_t grown = 0;
      std::vector<TileRect> added;
      for (std::uint32_t x = 0; x < columns_;) {
        if (!Changed(x, y)) {
          ++x;
          continue;
        }
        const std::uint32_t start = x;
        while (x < columns_ && Changed(x, y)) {
          ++x;
        }
        left = std::min(left, start), right = std::max(right, x);
        top = std::min(top, y), bottom = y + 1;
        if (many) {
          continue;
        }
        bool joined = false;
        for (std::size_t i = open; i < row_first; ++i) {
          TileRect& rect = rects[i];
          if (rect.x == start && rect.width == x - start && rect.y + rect.height == y) {
            ++rect.height;
            ++grown;
            joined = true;
            break;
          }
        }
        if (!joined) {
          added.push_back({start, y, x - start, 1});
        }
      }
      if (!grown) {
        open = row_first;
      }
      rects.insert(rects.end(), added.begin(), added.end());
      many = many || rects.size() > kMaxRects;
    }
    if (many) {
      rects.assign(1, {left, top, right - left, bottom - top});
    }
  }

  std::uint32_t first_page_, pitch_, columns_, rows_;
  bool all_ = true;  // nothing was loaded yet
  std::vector<std::uint64_t> bits_;
};

}  // namespace rex::gpu
