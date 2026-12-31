// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/settings/appearance_page.h"

#include <memory>
#include <utility>

#include "ash/session/session_controller_impl.h"
#include "ash/shell.h"
#include "ash/style/dark_light_mode_controller_impl.h"
#include "base/functional/bind.h"
#include "lumen/settings/settings_common.h"
#include "ui/views/layout/box_layout_view.h"

namespace kibaos::settings {

AppearancePage::AppearancePage() = default;
AppearancePage::~AppearancePage() = default;

std::u16string AppearancePage::Title() const {
  return u"Appearance";
}

std::vector<std::u16string> AppearancePage::Keywords() const {
  return {u"dark", u"light", u"theme", u"color"};
}

void AppearancePage::Build(views::View* parent) {
  auto* column = static_cast<views::BoxLayoutView*>(parent);
  auto* appearance = AddCard(column, u"Appearance");
  auto* dark_row = AddRow(appearance, u"Dark Mode");
  dark_mode_toggle_ = AddToggle(
      dark_row, u"Dark Mode",
      base::BindRepeating(&AppearancePage::OnDarkModeToggle,
                          weak_factory_.GetWeakPtr()));
}

void AppearancePage::Refresh() {
  if (!dark_mode_toggle_) {
    return;
  }
  ash::DarkLightModeControllerImpl* controller =
      ash::DarkLightModeControllerImpl::Get();
  // IsDarkModeEnabled() reads the session controller from Shell, so the
  // controller is only usable while the shell and its session exist.
  const bool available = controller != nullptr && ash::Shell::HasInstance() &&
                         ash::Shell::Get()->session_controller() != nullptr;
  dark_mode_toggle_->SetEnabled(available);
  dark_mode_toggle_->SetIsOn(available && controller->IsDarkModeEnabled());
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
