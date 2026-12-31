// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_SETTINGS_APPEARANCE_PAGE_H_
#define LUMEN_SETTINGS_APPEARANCE_PAGE_H_

#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "lumen/settings/settings_page.h"
#include "ui/views/controls/button/toggle_button.h"

namespace kibaos::settings {

// Appearance: light or dark mode.
class AppearancePage : public SettingsPage {
 public:
  AppearancePage();
  ~AppearancePage() override;

  // SettingsPage:
  std::u16string Title() const override;
  std::vector<std::u16string> Keywords() const override;
  void Build(views::View* parent) override;
  void Refresh() override;

 private:
  void OnDarkModeToggle();

  raw_ptr<views::ToggleButton> dark_mode_toggle_ = nullptr;
  base::WeakPtrFactory<AppearancePage> weak_factory_{this};
};

}  // namespace kibaos::settings

#endif  // LUMEN_SETTINGS_APPEARANCE_PAGE_H_
