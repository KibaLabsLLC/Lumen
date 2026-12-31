// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_SETTINGS_ABOUT_PAGE_H_
#define LUMEN_SETTINGS_ABOUT_PAGE_H_

#include "lumen/settings/settings_page.h"

namespace kibaos::settings {

// About: the product name and version.
class AboutPage : public SettingsPage {
 public:
  AboutPage();
  ~AboutPage() override;

  // SettingsPage:
  std::u16string Title() const override;
  std::vector<std::u16string> Keywords() const override;
  void Build(views::View* parent) override;
  void Refresh() override;
};

}  // namespace kibaos::settings

#endif  // LUMEN_SETTINGS_ABOUT_PAGE_H_
