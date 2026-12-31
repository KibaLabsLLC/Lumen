// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_SETTINGS_ABOUT_PAGE_H_
#define LUMEN_SETTINGS_ABOUT_PAGE_H_

#include "base/memory/raw_ptr.h"
#include "lumen/settings/settings_page.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/box_layout_view.h"

namespace kibaos::settings {

// About: the product name, version and a short plain description.
class AboutPage : public SettingsPage {
 public:
  AboutPage();
  ~AboutPage() override;

  // SettingsPage:
  std::u16string Title() const override;
  std::u16string Subtitle() const override;
  std::vector<std::u16string> Keywords() const override;
  void Build(views::View* parent) override;
  void Refresh() override;
  void ApplyColors() override;

 private:
  raw_ptr<views::BoxLayoutView> about_card_ = nullptr;
  raw_ptr<views::BoxLayoutView> advanced_card_ = nullptr;
  raw_ptr<views::Label> product_label_ = nullptr;
  raw_ptr<views::Label> version_label_ = nullptr;
  raw_ptr<views::Label> description_label_ = nullptr;
  raw_ptr<views::Label> built_on_label_ = nullptr;
};

}  // namespace kibaos::settings

#endif  // LUMEN_SETTINGS_ABOUT_PAGE_H_
