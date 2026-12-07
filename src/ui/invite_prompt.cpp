/**
 * @file        ui/invite_prompt.cpp
 * @brief       Online play: the prompt for an invite received from a friend's title (see
 *              ui/invite_prompt.h)
 *
 * @license     BSD 3-Clause License, as the rest of the SDK (LICENSE in the project root). Added on
 *              the recomp branch of ElGuslml/rexglue-sdk (RECOMP.md, change 92).
 */

#include "ui/invite_prompt.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <utility>

#include <imgui.h>

#include <rex/hid/input_system.h>
#include <rex/hid/pad.h>
#include <rex/logging/log_category.h>
#include <rex/ui/style.h>
#include <rex/ui/ui_system.h>

#include "ui/overlay/dialog_draw.h"

namespace rex::ui {
namespace {

constexpr u32 kMaxUsers = 4;

struct Texts {
  const char* title;
  const char* invites; /**< "{} invites you to play.", {} for the name. */
  const char* join;
  const char* ignore;
};

/** The texts for an XLanguage; the languages without texts get English. */
const Texts& TextsFor(u32 language) {
  static const Texts kEnglish = {"Invite", "{} invites you to play.", "Join", "Ignore"};
  static const Texts kGerman = {"Einladung", "{} lädt dich zum Spielen ein.", "Beitreten",
                                "Ignorieren"};
  static const Texts kFrench = {"Invitation", "{} vous invite à jouer.", "Rejoindre", "Ignorer"};
  static const Texts kSpanish = {"Invitación", "{} te invita a jugar.", "Unirse", "Ignorar"};
  static const Texts kItalian = {"Invito", "{} ti invita a giocare.", "Unisciti", "Ignora"};
  static const Texts kPortuguese = {"Convite", "{} convida você para jogar.", "Entrar", "Ignorar"};
  switch (language) {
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

}  // namespace

/** The dialog, drawn with the overlays. Every hook runs on the UI thread. */
class InvitePrompt::Dialog final : public DialogBase {
 public:
  Dialog(InvitePrompt& owner, u32 language) : owner_(owner), texts_(TextsFor(language)) {}

  /** Drawn with the title's frames: the title keeps running behind the dialog. */
  bool NeedsContinuousPaint() const override { return false; }

  /** The title reads the pads at rest while the dialog shows, not while it waits. */
  bool WantsExclusiveInput() const override { return shown_; }

  void OnClose() override {
    owner_.dialog_added_ = false;
    {
      std::lock_guard lock(owner_.mutex_);
      owner_.open_ = false;
    }
    // An invite that came as this one was answered gets a dialog of its own.
    InvitePrompt& owner = owner_;
    owner.ui_.PostTask([&owner] { owner.OpenDialog(); });
  }

  bool Draw(ImGuiIO& io) override {
    std::string inviter;
    std::shared_ptr<MoveOnlyFunction<bool()>> condition;
    {
      std::lock_guard lock(owner_.mutex_);
      if (!owner_.answer_) {
        return false;
      }
      inviter = owner_.inviter_;
      condition = owner_.condition_;
    }
    if (!shown_) {
      // Unseen until the title allows it.
      if (condition && *condition && !(*condition)()) {
        return true;
      }
      shown_ = true;
      {
        std::lock_guard lock(owner_.mutex_);
        owner_.open_ = true;
      }
      REXUI_INFO("[invite_prompt] {} invites you to play (A: join, B: ignore)", inviter);
    }

    // The controller: a new press of A joins, of B ignores.
    bool join = false;
    bool ignore = false;
    PollController(&join, &ignore);
    // The keyboard: Enter joins, Escape ignores.
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) ||
        ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
      join = true;
    } else if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
      ignore = true;
    }

    std::string message = texts_.invites;
    if (const size_t at = message.find("{}"); at != std::string::npos) {
      message.replace(at, 2, inviter);
    }

    // DialogStyle, in Barlow, scaled with the screen's height. The layout in pixels of a 720-line
    // screen, as the quit prompt's.
    constexpr f32 kPad = 28.0f;
    constexpr f32 kTitleEm = 13.0f;
    constexpr f32 kMessageEm = 18.0f;
    constexpr f32 kChoiceHeight = 40.0f;
    constexpr f32 kGap = 12.0f;
    const f32 scale = dialog::Painter::ScaleFor(io);
    const dialog::Painter back(owner_.ui_, ImGui::GetBackgroundDrawList(), scale);
    const DialogStyle& style = back.style();
    const f32 max_text = std::min(back.Px(520.0f), io.DisplaySize.x - back.Px(96.0f));
    const f32 message_width =
        std::min(back.Measure(DialogFont::kSemiBold, kMessageEm, message), max_text);
    const f32 message_height = back.Paragraph(DialogFont::kSemiBold, kMessageEm, ImVec2(0, 0),
                                              max_text, style.text, message, 0, false);
    const f32 join_width = ChoiceWidth(back, texts_.join);
    const f32 ignore_width = ChoiceWidth(back, texts_.ignore);
    const f32 choices_width = join_width + back.Px(kGap) + ignore_width;
    const f32 width =
        std::max({message_width, choices_width, back.Px(300.0f)}) + back.Px(kPad) * 2.0f;
    const f32 title_height = back.LineHeight(kTitleEm);
    const f32 height = back.Px(kPad) * 2.0f + title_height + back.Px(8.0f) + message_height +
                       back.Px(22.0f) + back.Px(kChoiceHeight);
    const ImVec2 min(std::floor((io.DisplaySize.x - width) * 0.5f),
                     std::floor((io.DisplaySize.y - height) * 0.5f));
    const ImVec2 max(min.x + width, min.y + height);

    // The game dimmed behind the dialog, the card.
    back.list()->AddRectFilled(ImVec2(0, 0), io.DisplaySize, back.Pack(style.dim_background));
    back.Shadow(min, max, style.rounding);
    back.Rect(min, max, style.background, style.rounding);
    back.Border(min, max, style.border, style.rounding);

    ImGui::SetNextWindowPos(min, ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(width, height), ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##invite_prompt", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
                     ImGuiWindowFlags_NoNav);
    const dialog::Painter p(owner_.ui_, ImGui::GetWindowDrawList(), scale);
    // The title, then the message, centered line by line.
    const f32 title_width = p.Measure(DialogFont::kCondensedBold, kTitleEm, texts_.title, 0.08f);
    p.Text(DialogFont::kCondensedBold, kTitleEm,
           ImVec2(min.x + (width - title_width) * 0.5f, min.y + p.Px(kPad)), style.accent,
           texts_.title, 0.08f);
    p.Paragraph(
        DialogFont::kSemiBold, kMessageEm,
        ImVec2(min.x + (width - max_text) * 0.5f, min.y + p.Px(kPad) + title_height + p.Px(8.0f)),
        max_text, style.text, message, 0, true, 0.5f);
    // The two choices, centered under the message.
    const f32 choice_y = max.y - p.Px(kPad) - p.Px(kChoiceHeight);
    const f32 choice_x = min.x + (width - choices_width) * 0.5f;
    ImGui::SetCursorScreenPos(ImVec2(choice_x, choice_y));
    if (Choice(p, "##join", 'A', Color::FromRGBA(0.376f, 0.690f, 0.188f, 1.0f), texts_.join,
               join_width)) {
      join = true;
    }
    ImGui::SetCursorScreenPos(ImVec2(choice_x + join_width + p.Px(kGap), choice_y));
    if (Choice(p, "##ignore", 'B', Color::FromRGBA(0.784f, 0.188f, 0.188f, 1.0f), texts_.ignore,
               ignore_width)) {
      ignore = true;
    }
    ImGui::End();
    ImGui::PopStyleVar();

    if (join || ignore) {
      REXUI_INFO("[invite_prompt] {}", join ? "Joining" : "Ignored");
      owner_.Answer(join);
      return false;
    }
    return true;
  }

 private:
  /** A new press of A or B on any user's controller; the first read only records what is held. */
  void PollController(bool* join, bool* ignore) {
    rex::hid::IInputSystem* input = owner_.input_;
    if (!input) {
      return;
    }
    for (u32 user = 0; user < kMaxUsers; ++user) {
      const auto read = input->GetStateForUI(user);
      const u16 buttons = read ? static_cast<u16>(read->buttons) : 0;
      const u16 pressed = primed_ ? static_cast<u16>(buttons & ~previous_[user]) : 0;
      previous_[user] = buttons;
      *join = *join || (pressed & rex::hid::kPadA) != 0;
      *ignore = *ignore || (pressed & rex::hid::kPadB) != 0;
    }
    primed_ = true;
  }

  /**
   * A choice: a rounded button with the controller button as a colored disc with its letter, then
   * the label.
   */
  static f32 ChoiceWidth(const dialog::Painter& p, const char* label) {
    return p.Px(14.0f + 24.0f + 10.0f + 18.0f) + p.Measure(DialogFont::kSemiBold, 15.0f, label);
  }

  /** Draws a choice. Clickable. */
  static bool Choice(const dialog::Painter& p, const char* id, char letter, Color color,
                     const char* label, f32 width) {
    const DialogStyle& style = p.style();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 size(width, p.Px(40.0f));
    const bool clicked = ImGui::InvisibleButton(id, size);
    const bool hovered = ImGui::IsItemHovered();
    p.Rect(origin, ImVec2(origin.x + size.x, origin.y + size.y),
           hovered ? style.hover : style.raised, 20.0f);
    const f32 disc = p.Px(24.0f);
    const ImVec2 center(origin.x + p.Px(14.0f) + disc * 0.5f, origin.y + size.y * 0.5f);
    p.list()->AddCircleFilled(center, disc * 0.5f, p.Pack(color));
    const char text[2] = {letter, 0};
    const f32 letter_width = p.Measure(DialogFont::kCondensedBold, 14.0f, text);
    p.Text(DialogFont::kCondensedBold, 14.0f,
           ImVec2(center.x - letter_width * 0.5f, center.y - p.LineHeight(14.0f) * 0.5f),
           colors::kWhite, text);
    p.Text(DialogFont::kSemiBold, 15.0f,
           ImVec2(origin.x + p.Px(14.0f) + disc + p.Px(10.0f),
                  origin.y + (size.y - p.LineHeight(15.0f)) * 0.5f),
           style.text, label);
    return clicked;
  }

  InvitePrompt& owner_;
  const Texts& texts_;
  bool shown_ = false;
  bool primed_ = false;
  std::array<u16, kMaxUsers> previous_{};
};

InvitePrompt::InvitePrompt(IUISystem& ui) : ui_(ui) {}

InvitePrompt::~InvitePrompt() {
  Answer(false);
}

void InvitePrompt::Attach(rex::hid::IInputSystem* input) {
  input_ = input;
  attached_ = true;
  OpenDialog();
}

void InvitePrompt::Detach() {
  attached_ = false;
  input_ = nullptr;
  // The window's dialogs go with it, without closing: a next window adds its own.
  dialog_added_ = false;
  Answer(false);
}

void InvitePrompt::Show(std::string inviter, MoveOnlyFunction<void(bool)> answer) {
  MoveOnlyFunction<void(bool)> replaced;
  {
    std::lock_guard lock(mutex_);
    // A newer invite replaces the one not answered yet.
    replaced = std::move(answer_);
    inviter_ = std::move(inviter);
    answer_ = std::move(answer);
  }
  if (replaced) {
    replaced(false);
  }
  if (ui_.IsHeadless() || !ui_.HasWindow()) {
    REXUI_INFO("[invite_prompt] No window: the invite is ignored");
    Answer(false);
    return;
  }
  ui_.PostTask([this] { OpenDialog(); });
}

void InvitePrompt::SetCondition(MoveOnlyFunction<bool()> condition) {
  std::lock_guard lock(mutex_);
  condition_ =
      condition ? std::make_shared<MoveOnlyFunction<bool()>>(std::move(condition)) : nullptr;
}

bool InvitePrompt::IsOpen() const {
  std::lock_guard lock(mutex_);
  return open_;
}

void InvitePrompt::OpenDialog() {
  if (!attached_ || dialog_added_) {
    return;
  }
  {
    std::lock_guard lock(mutex_);
    if (!answer_) {
      return;
    }
  }
  dialog_added_ = true;
  ui_.AddDialog(std::make_unique<Dialog>(*this, ui_.GetOverlayLanguage()));
}

bool InvitePrompt::Answer(bool accept) {
  MoveOnlyFunction<void(bool)> answer;
  {
    std::lock_guard lock(mutex_);
    answer = std::move(answer_);
    answer_ = nullptr;
    open_ = false;
  }
  if (!answer) {
    return false;
  }
  answer(accept);
  return true;
}

}  // namespace rex::ui
