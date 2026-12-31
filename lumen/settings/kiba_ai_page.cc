// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/settings/kiba_ai_page.h"

#include <memory>
#include <string>
#include <utility>

#include "ash/style/switch.h"
#include "ash/system/kibaos/kiba_assistant_bridge.h"
#include "base/functional/bind.h"
#include "lumen/settings/settings_common.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/size.h"
#include "ui/views/background.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/layout/box_layout_view.h"

namespace kibaos::settings {

KibaAiPage::KibaAiPage() = default;

KibaAiPage::~KibaAiPage() {
  if (observing_) {
    ash::kibaos::RemoveKibaAssistantObserver(this);
    observing_ = false;
  }
}

std::u16string KibaAiPage::Title() const {
  return u"Kiba AI";
}

std::u16string KibaAiPage::Subtitle() const {
  return u"Voice helper and assistant";
}

std::vector<std::u16string> KibaAiPage::Keywords() const {
  return {u"gummi", u"assistant", u"voice", u"microphone", u"ask", u"ai"};
}

void KibaAiPage::Build(views::View* parent) {
  const bool dark = IsDarkMode();
  auto* column = static_cast<views::BoxLayoutView*>(parent);
  auto* card = AddCard(column, u"Kiba AI");
  card_ = card;
  if (!card->children().empty()) {
    title_label_ = static_cast<views::Label*>(card->children().front().get());
  }

  auto* status_row = AddRow(card, u"Assistant");
  if (!status_row->children().empty()) {
    row_label_ = static_cast<views::Label*>(status_row->children().front().get());
  }
  status_label_ = status_row->AddChildView(std::make_unique<views::Label>());
  status_label_->SetEnabledColor(MutedTextColor(dark));
  status_label_->SetAutoColorReadabilityEnabled(false);

  auto* mute_row = AddRow(card, u"Mute microphone");
  if (!mute_row->children().empty()) {
    mute_label_ =
        static_cast<views::Label*>(mute_row->children().front().get());
  }
  mute_toggle_ = AddToggle(
      mute_row, u"Mute Kiba AI",
      base::BindRepeating(&KibaAiPage::OnMuteToggle,
                          weak_factory_.GetWeakPtr()));

  auto* action_row = card->AddChildView(std::make_unique<views::BoxLayoutView>());
  action_row->SetOrientation(views::BoxLayout::Orientation::kHorizontal);
  action_row->SetCrossAxisAlignment(views::LayoutAlignment::kCenter);
  action_row->SetBetweenChildSpacing(kRowSpacing);
  talk_button_ = action_row->AddChildView(std::make_unique<views::LabelButton>(
      base::BindRepeating(&KibaAiPage::OnTalkPressed,
                          weak_factory_.GetWeakPtr()),
      u"Talk to Kiba AI"));
  talk_button_->SetHorizontalAlignment(gfx::ALIGN_CENTER);
  talk_button_->SetMinSize(gfx::Size(140, 32));
  talk_button_->SetAccessibleName(u"Talk to Kiba AI");
  talk_button_->SetEnabledTextColors(AccentTextColor(dark));
  talk_button_->SetBackground(
      views::CreateRoundedRectBackground(ControlOffColor(dark), 12));

  hint_label_ = AddStatusLabel(
      card,
      u"Say the wake word, click the sparkle in the top bar or dock, or type "
      u"in launcher search to ask. The microphone is off while it is muted.");
  hint_label_->SetMaxLines(4);

  observing_ = true;
  ash::kibaos::AddKibaAssistantObserver(this);
  Refresh();
}

void KibaAiPage::Refresh() {
  if (!status_label_ || !mute_toggle_ || !talk_button_) {
    return;
  }
  const bool available = ash::kibaos::KibaAssistantHasActions();
  const ash::kibaos::KibaAssistantSnapshot snapshot =
      ash::kibaos::GetKibaAssistantSnapshot();
  std::u16string status;
  if (!available) {
    status = u"Not available. The assistant is not installed.";
  } else {
    status = ash::kibaos::KibaAssistantStateText(snapshot.state);
    if (snapshot.state == ash::kibaos::KibaAssistantState::kUnavailable) {
      status += u". Ask once to start it.";
    }
    if (snapshot.muted) {
      status += u" (microphone muted)";
    }
  }
  status_label_->SetText(status);
  mute_toggle_->SetEnabled(available);
  mute_toggle_->SetIsOn(snapshot.muted);
  talk_button_->SetEnabled(available);
}

void KibaAiPage::ApplyColors() {
  const bool dark = IsDarkMode();
  if (card_) {
    card_->SetBackground(
        views::CreateRoundedRectBackground(CardColor(dark), kCardRadius));
  }
  if (title_label_) {
    title_label_->SetEnabledColor(TextColor(dark));
  }
  if (row_label_) {
    row_label_->SetEnabledColor(TextColor(dark));
  }
  if (status_label_) {
    status_label_->SetEnabledColor(MutedTextColor(dark));
  }
  if (mute_label_) {
    mute_label_->SetEnabledColor(TextColor(dark));
  }
  if (hint_label_) {
    hint_label_->SetEnabledColor(MutedTextColor(dark));
  }
  if (mute_toggle_) {
    mute_toggle_->SetTrackOffColor(ControlOffColor(dark));
  }
  if (talk_button_) {
    talk_button_->SetEnabledTextColors(AccentTextColor(dark));
    talk_button_->SetBackground(
        views::CreateRoundedRectBackground(ControlOffColor(dark), 12));
  }
}

void KibaAiPage::OnKibaAssistantChanged() {
  Refresh();
}

void KibaAiPage::OnMuteToggle() {
  if (!mute_toggle_) {
    return;
  }
  ash::kibaos::KibaAssistantSetMuted(mute_toggle_->GetIsOn());
  Refresh();
}

void KibaAiPage::OnTalkPressed() {
  ash::kibaos::KibaAssistantToggleTalk();
  Refresh();
}

}  // namespace kibaos::settings
