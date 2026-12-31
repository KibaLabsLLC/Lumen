// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_SETTINGS_APPEARANCE_PAGE_H_
#define LUMEN_SETTINGS_APPEARANCE_PAGE_H_

#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "lumen/settings/settings_page.h"
#include "ui/views/controls/button/toggle_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/box_layout_view.h"

namespace kibaos::settings {

// Appearance: light or dark mode.
class AppearancePage : public SettingsPage {
 public:
  AppearancePage();
  ~AppearancePage() override;

  // SettingsPage:
  std::u16string Title() const override;
  std::u16string Subtitle() const override;
  std::vector<std::u16string> Keywords() const override;
  void Build(views::View* parent) override;
  void Refresh() override;
  void ApplyColors() override;

 private:
  void OnDarkModeToggle();

  raw_ptr<views::BoxLayoutView> card_ = nullptr;
  raw_ptr<views::Label> title_label_ = nullptr;
  raw_ptr<views::Label> row_label_ = nullptr;
  raw_ptr<views::ToggleButton> dark_mode_toggle_ = nullptr;
  raw_ptr<views::Label> hint_label_ = nullptr;
  raw_ptr<views::Label> state_label_ = nullptr;
  base::WeakPtrFactory<AppearancePage> weak_factory_{this};
};

}  // namespace kibaos::settings

#endif  // LUMEN_SETTINGS_APPEARANCE_PAGE_H_
