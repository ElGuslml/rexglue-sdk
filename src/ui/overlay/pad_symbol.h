/**
 * @file        ui/overlay/pad_symbol.h
 * @brief       A face button's PlayStation symbol, in place of the Xbox 360's letter (internal)
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <algorithm>
#include <string_view>

#include "ui/overlay/dialog_draw.h"

namespace rex::ui::dialog {

/**
 * On a PS5, the symbol of the button at the place of the Xbox 360's `letter` (A cross, B circle, X square, Y triangle),
 * `radius` from its center. False elsewhere, and for another button: the caller writes the letter.
 */
inline bool DrawPadSymbol([[maybe_unused]] const Painter& p, [[maybe_unused]] ImVec2 center, [[maybe_unused]] f32 radius,
                          [[maybe_unused]] Color color, [[maybe_unused]] std::string_view letter) {
#ifdef __PROSPERO__
  const ImU32 ink = p.Pack(color);
  const f32 thick = std::max(1.5f, radius * 0.36f);
  if (letter == "A") {
    const f32 d = radius * 0.8f;
    p.list()->AddLine(ImVec2(center.x - d, center.y - d), ImVec2(center.x + d, center.y + d), ink, thick);
    p.list()->AddLine(ImVec2(center.x + d, center.y - d), ImVec2(center.x - d, center.y + d), ink, thick);
  } else if (letter == "B") {
    p.list()->AddCircle(center, radius * 0.95f, ink, 0, thick);
  } else if (letter == "X") {
    const f32 d = radius * 0.8f;
    p.list()->AddRect(ImVec2(center.x - d, center.y - d), ImVec2(center.x + d, center.y + d), ink, 0.0f, 0, thick);
  } else if (letter == "Y") {
    p.list()->AddTriangle(ImVec2(center.x, center.y - radius * 1.05f), ImVec2(center.x + radius, center.y + radius * 0.7f),
                          ImVec2(center.x - radius, center.y + radius * 0.7f), ink, thick);
  } else {
    return false;
  }
  return true;
#else
  return false;
#endif
}

}  // namespace rex::ui::dialog
