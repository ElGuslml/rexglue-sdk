/**
 * @file        ui/quit_prompt.cpp
 * @brief       A confirmation before quitting (see ui/quit_prompt.h)
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include "ui/quit_prompt.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <memory>
#include <string>
#include <string_view>

#include <imgui.h>

#include <rex/logging/log_category.h>
#include <rex/platform/locale.h>
#include <rex/setting.h>
#include <rex/ui/ui_system.h>

namespace rex::ui {
namespace {

using Clock = std::chrono::steady_clock;

/**
 * The prompt counts as offered for this long after the title's last Offer: a few frames at 30 FPS,
 * so that a read of the pads between two offers still sees it.
 */
constexpr auto kOfferWindow = std::chrono::milliseconds(150);

struct Texts {
  const char* question;
  const char* quit;
  const char* cancel;
};

/**
 * The texts for an XLanguage. The default ImGui font has Latin-1 and, on Windows, Japanese: the
 * languages it cannot draw (Korean, Chinese, Polish, Russian) get English.
 */
const Texts& TextsFor(u32 language) {
  static const Texts kEnglish = {"Are you sure you want to quit the game?", "Quit", "Cancel"};
  static const Texts kJapanese = {"ゲームを終了しますか？", "終了", "キャンセル"};
  static const Texts kGerman = {"Möchtest du das Spiel wirklich beenden?", "Beenden", "Abbrechen"};
  static const Texts kFrench = {"Voulez-vous vraiment quitter le jeu ?", "Quitter", "Annuler"};
  static const Texts kSpanish = {"¿Estás seguro de que quieres salir del juego?", "Salir",
                                 "Cancelar"};
  static const Texts kItalian = {"Vuoi davvero uscire dal gioco?", "Esci", "Annulla"};
  static const Texts kPortuguese = {"Tem certeza de que deseja sair do jogo?", "Sair", "Cancelar"};
  switch (language) {
    case 2:
      return kJapanese;
    case 3:
      return kGerman;
    case 4:
      return kFrench;
    case 5:
      return kSpanish;
    case 6:
      return kItalian;
    case 9:
      return kPortuguese;
    default:
      return kEnglish;
  }
}

/** The XLanguage of a host language code, 0 for one the console does not have. */
u32 LanguageForCode(std::string_view code) {
  constexpr std::pair<std::string_view, u32> kCodes[] = {
      {"en", 1}, {"ja", 2}, {"de", 3}, {"fr", 4},  {"es", 5},  {"it", 6},
      {"ko", 7}, {"zh", 8}, {"pt", 9}, {"pl", 11}, {"ru", 12},
  };
  for (const auto& [name, language] : kCodes) {
    if (code == name) {
      return language;
    }
  }
  return 0;
}

}  // namespace

/** The dialog, drawn with the overlays. Every hook runs on the UI thread. */
class QuitPrompt::Dialog final : public DialogBase {
 public:
  Dialog(QuitPrompt& owner, u32 language) : owner_(owner), texts_(TextsFor(language)) {}

  /**
   * Drawn with the title's frames, not at the host's refresh rate: the title keeps running behind
   * the dialog.
   */
  bool NeedsContinuousPaint() const override { return false; }

  /** The title reads the pads at rest while the dialog shows. */
  bool WantsExclusiveInput() const override { return true; }

  void OnClose() override {
    {
      std::lock_guard lock(owner_.mutex_);
      owner_.open_ = false;
    }
    if (!accepted_) {
      REXUI_INFO("[quit_prompt] Cancelled");
    }
  }

  bool Draw(ImGuiIO& io) override {
    // The controller: a new press of A accepts, of B cancels (QuitPrompt::Filter).
    if (owner_.accept_.exchange(false)) {
      Accept();
    } else if (owner_.cancel_.exchange(false)) {
      cancelled_ = true;
    }
    // The keyboard: Enter accepts, Escape cancels.
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
        ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
      Accept();
    } else if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
      cancelled_ = true;
    }
    if (cancelled_ && !accepted_) {
      return false;
    }

    // The default font is a 10-pixel bitmap font: scaled by whole steps with the screen's height,
    // so that the text is about 1/36 of it.
    const f32 scale = std::max(1.0f, std::floor(io.DisplaySize.y / 360.0f));

    // The game dimmed behind the dialog.
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), io.DisplaySize,
                                                  IM_COL32(0, 0, 0, 150));

    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * scale, 10.0f * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10.0f * scale, 8.0f * scale));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 4.0f * scale);
    ImGui::Begin("##quit_prompt", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar);
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * scale);
    ImGui::TextUnformatted(texts_.question);
    ImGui::Dummy(ImVec2(0, 4.0f * scale));
    // The two choices, centered under the question.
    const f32 width_a = ChoiceWidth(texts_.quit, scale);
    const f32 width_b = ChoiceWidth(texts_.cancel, scale);
    const f32 gap = 24.0f * scale;
    const f32 offset = (ImGui::GetContentRegionAvail().x - (width_a + gap + width_b)) * 0.5f;
    if (offset > 0) {
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + offset);
    }
    if (Choice("##quit", 'A', IM_COL32(96, 176, 48, 255), texts_.quit, scale)) {
      Accept();
    }
    ImGui::SameLine(0, gap);
    if (Choice("##cancel", 'B', IM_COL32(200, 48, 48, 255), texts_.cancel, scale)) {
      cancelled_ = true;
    }
    ImGui::PopFont();
    ImGui::End();
    ImGui::PopStyleVar(3);
    // After an accept the dialog stays, and the title's input blocked, until the window closes.
    return accepted_ || !cancelled_;
  }

 private:
  void Accept() {
    if (accepted_ || cancelled_) {
      return;
    }
    accepted_ = true;
    REXUI_INFO("[quit_prompt] Quitting");
    if (owner_.close_) {
      owner_.close_();
    }
  }

  /** A choice: the controller button as a colored disc with its letter, then the label. */
  static f32 ChoiceWidth(const char* label, f32 scale) {
    const f32 disc = ImGui::GetTextLineHeight() * 1.5f;
    return disc + 6.0f * scale + ImGui::CalcTextSize(label).x;
  }

  /** Draws a choice. Clickable. */
  static bool Choice(const char* id, char letter, ImU32 color, const char* label, f32 scale) {
    const f32 line = ImGui::GetTextLineHeight();
    const f32 disc = line * 1.5f;
    const ImVec2 size(ChoiceWidth(label, scale), disc);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(id, size);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 center(origin.x + disc * 0.5f, origin.y + disc * 0.5f);
    if (ImGui::IsItemHovered()) {
      draw->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y),
                          IM_COL32(255, 255, 255, 30), 4.0f * scale);
    }
    draw->AddCircleFilled(center, disc * 0.5f, color);
    const char text[2] = {letter, 0};
    const ImVec2 letter_size = ImGui::CalcTextSize(text);
    draw->AddText(ImVec2(center.x - letter_size.x * 0.5f, center.y - letter_size.y * 0.5f),
                  IM_COL32(255, 255, 255, 255), text);
    draw->AddText(ImVec2(origin.x + disc + 6.0f * scale, origin.y + (disc - line) * 0.5f),
                  ImGui::GetColorU32(ImGuiCol_Text), label);
    return clicked;
  }

  QuitPrompt& owner_;
  const Texts& texts_;
  bool accepted_ = false;
  bool cancelled_ = false;
};

QuitPrompt::QuitPrompt(IUISystem& ui, UISettings& settings) : ui_(ui), settings_(settings) {}

QuitPrompt::~QuitPrompt() = default;

void QuitPrompt::Attach(rex::hid::IInputSystem* input, ISettingsRegistry* registry,
                        MoveOnlyFunction<void()> close) {
  input_ = input;
  registry_ = registry;
  close_ = std::move(close);
  if (input_) {
    filter_guard_ =
        input_->SetHostInputFilter([this](u32 user, const rex::hid::PadState& state, bool blocked) {
          return Filter(user, state, blocked);
        });
  }
}

void QuitPrompt::Detach() {
  filter_guard_.Reset();
  input_ = nullptr;
  registry_ = nullptr;
  close_ = {};
  std::lock_guard lock(mutex_);
  open_ = false;
}

void QuitPrompt::Offer() {
  offered_at_.store(Clock::now().time_since_epoch().count(), std::memory_order_relaxed);
}

void QuitPrompt::SetCondition(MoveOnlyFunction<bool()> condition) {
  std::lock_guard lock(mutex_);
  condition_ = std::move(condition);
}

void QuitPrompt::SetLanguage(u32 xlanguage) {
  language_.store(xlanguage, std::memory_order_relaxed);
}

bool QuitPrompt::IsOpen() const {
  std::lock_guard lock(mutex_);
  return open_;
}

bool QuitPrompt::Filter(u32 user, const rex::hid::PadState& state, bool blocked) {
  if (user >= buttons_.size()) {
    return false;
  }
  std::lock_guard lock(mutex_);
  const u16 pressed = static_cast<u16>(state.buttons & ~buttons_[user]);
  buttons_[user] = state.buttons;
  if (open_) {
    // The dialog's answer, taken by its next frame. The press of B that opened it is held already.
    if ((pressed & rex::hid::kPadA) != 0) {
      accept_.store(true);
    } else if ((pressed & rex::hid::kPadB) != 0) {
      cancel_.store(true);
    }
    // Until the dialog's block begins, the title must not see the pads either.
    return true;
  }
  // Another dialog or overlay has the pads: its B is not the title's.
  if (blocked || !(pressed & rex::hid::kPadB) || !settings_.quit_prompt.Get()) {
    return false;
  }
  const i64 offered_at = offered_at_.load(std::memory_order_relaxed);
  const bool offered =
      (offered_at != 0 &&
       Clock::now().time_since_epoch() - Clock::duration(offered_at) < kOfferWindow) ||
      (condition_ && condition_());
  if (!offered) {
    return false;
  }
  accept_.store(false);
  cancel_.store(false);
  open_ = true;
  ui_.PostTask([this] { OpenDialog(); });
  return true;
}

void QuitPrompt::OpenDialog() {
  if (!input_) {
    std::lock_guard lock(mutex_);
    open_ = false;
    return;
  }
  ui_.AddDialog(std::make_unique<Dialog>(*this, ResolveLanguage()));
  REXUI_INFO("[quit_prompt] Quit the game? (A: quit, B: cancel)");
}

u32 QuitPrompt::ResolveLanguage() const {
  if (const u32 language = language_.load(std::memory_order_relaxed)) {
    return language;
  }
  if (registry_) {
    if (auto setting = registry_->Find("kernel.user_language")) {
      const std::string text = (*setting)->GetText();
      u32 language = 0;
      std::from_chars(text.data(), text.data() + text.size(), language);
      if (language) {
        return language;
      }
    }
  }
  // kernel.user_language 0 follows the host's language.
  for (const platform::HostLocale& locale : ui_.GetPreferredLocales()) {
    if (const u32 language = LanguageForCode(locale.language)) {
      return language;
    }
  }
  return 1;
}

}  // namespace rex::ui
