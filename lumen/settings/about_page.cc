// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/settings/about_page.h"

#include <memory>

#include "base/strings/utf_string_conversions.h"
#include "components/version_info/version_info.h"
#include "lumen/settings/settings_common.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/box_layout_view.h"

namespace kibaos::settings {

AboutPage::AboutPage() = default;
AboutPage::~AboutPage() = default;

std::u16string AboutPage::Title() const {
  return u"About";
}

std::vector<std::u16string> AboutPage::Keywords() const {
  return {u"version", u"update", u"system", u"info", u"kibaos", u"lumen"};
}

void AboutPage::Build(views::View* parent) {
  const bool dark = IsDarkMode();
  auto* column = static_cast<views::BoxLayoutView*>(parent);
  auto* about = AddCard(column, u"About");
  auto* product =
      about->AddChildView(std::make_unique<views::Label>(u"KibaOS"));
  product->SetEnabledColor(TextColor(dark));
  product->SetAutoColorReadabilityEnabled(false);

  const std::u16string version =
      base::UTF8ToUTF16(version_info::GetProductName()) + u" " +
      base::UTF8ToUTF16(version_info::GetVersionNumber());
  auto* version_label = about->AddChildView(
      std::make_unique<views::Label>(u"Base version: " + version));
  version_label->SetFontList(gfx::FontList().DeriveWithSizeDelta(-1));
  version_label->SetEnabledColor(MutedTextColor(dark));
  version_label->SetAutoColorReadabilityEnabled(false);

  auto* description = about->AddChildView(std::make_unique<views::Label>(
      u"KibaOS is a desktop built on LumenDE. It runs apps and draws its own "
      u"windows without a browser."));
  description->SetFontList(gfx::FontList().DeriveWithSizeDelta(-1));
  description->SetEnabledColor(MutedTextColor(dark));
  description->SetAutoColorReadabilityEnabled(false);
  description->SetMultiLine(true);
}

void AboutPage::Refresh() {}

}  // namespace kibaos::settings
