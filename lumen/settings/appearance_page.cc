// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/settings/appearance_page.h"

#include <memory>
#include <utility>

#include "ash/session/session_controller_impl.h"
#include "ash/shell.h"
#include "ash/style/dark_light_mode_controller_impl.h"
#include "ash/style/switch.h"
#include "base/functional/bind.h"
#include "lumen/settings/settings_common.h"
#include "ui/gfx/font_list.h"
#include "ui/views/background.h"
#include "ui/views/layout/box_layout_view.h"

namespace kibaos::settings {

AppearancePage::AppearancePage() = default;
AppearancePage::~AppearancePage() = default;

std::u16string AppearancePage::Title() const {
  return u"Appearance";
}

std::u16string AppearancePage::Subtitle() const {
  return u"Light and dark look";
}

std::vector<std::u16string> AppearancePage::Keywords() const {
  return {u"dark", u"light", u"theme", u"color", u"black", u"night"};
}

void AppearancePage::Build(views::View* parent) {
  const bool dark = IsDarkMode();
  auto* column = static_cast<views::BoxLayoutView*>(parent);
  auto* appearance = AddCard(column, u"Appearance");
  card_ = appearance;
  if (!appearance->children().empty()) {
    title_label_ =
        static_cast<views::Label*>(appearance->children().front().get());
  }

  auto* dark_row = AddRow(appearance, u"Dark mode");
  if (!dark_row->children().empty()) {
    row_label_ = static_cast<views::Label*>(dark_row->children().front().get());
  }
  dark_mode_toggle_ = AddToggle(
      dark_row, u"Dark mode",
      base::BindRepeating(&AppearancePage::OnDarkModeToggle,
                          weak_factory_.GetWeakPtr()));

  hint_label_ = AddStatusLabel(appearance, u"Make windows and menus darker.");
  hint_label_->SetMaxLines(2);
  hint_label_->SetEnabledColor(MutedTextColor(dark));

  // Shown only when the switch cannot be used yet, with the next step.
  state_label_ = AddStatusLabel(appearance, u"Sign in to change this.");
  state_label_->SetMaxLines(2);
  state_label_->SetVisible(false);
}

void AppearancePage::Refresh() {
  if (!dark_mode_toggle_) {
    return;
  }
  ash::DarkLightModeControllerImpl* controller =
      ash::DarkLightModeControllerImpl::Get();
  // IsDarkModeEnabled() reads the session controller from Shell, so the
  // controller is only usable while the shell and its session exist.
  const bool readable = controller != nullptr && ash::Shell::HasInstance() &&
                        ash::Shell::Get()->session_controller() != nullptr;
  // Changing the mode also needs the signed-in user's settings.
  const bool ready =
      readable &&
      ash::Shell::Get()->session_controller()->GetActivePrefService() != nullptr;

  dark_mode_toggle_->SetEnabled(ready);
  dark_mode_toggle_->SetIsOn(readable && controller->IsDarkModeEnabled());

  if (state_label_) {
    state_label_->SetText(ready ? u"" : u"Sign in to change this.");
    state_label_->SetVisible(!ready);
  }
}

void AppearancePage::ApplyColors() {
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
  if (hint_label_) {
    hint_label_->SetEnabledColor(MutedTextColor(dark));
  }
  if (state_label_) {
    state_label_->SetEnabledColor(MutedTextColor(dark));
  }
  if (dark_mode_toggle_) {
    dark_mode_toggle_->SetTrackOffColor(ControlOffColor(dark));
  }
}

void AppearancePage::OnDarkModeToggle() {
  // Toggling requires the active user's prefs; without them the controller
  // would dereference a null pref service. Leave the switch in its old
  // state when prefs are not ready yet.
  ash::DarkLightModeControllerImpl* controller =
      ash::DarkLightModeControllerImpl::Get();
  if (!controller || !ash::Shell::HasInstance() ||
      !ash::Shell::Get()->session_controller() ||
      !ash::Shell::Get()->session_controller()->GetActivePrefService()) {
    Refresh();
    return;
  }
  controller->ToggleColorMode();
  Refresh();
}

}  // namespace kibaos::settings
