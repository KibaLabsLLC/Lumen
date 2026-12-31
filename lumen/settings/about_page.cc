// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/settings/about_page.h"

#include <memory>
#include <string>

#include "base/strings/utf_string_conversions.h"
#include "components/version_info/version_info.h"
#include "lumen/settings/settings_common.h"
#include "ui/views/background.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/box_layout_view.h"

namespace kibaos::settings {

AboutPage::AboutPage() = default;
AboutPage::~AboutPage() = default;

std::u16string AboutPage::Title() const {
  return u"About";
}

std::u16string AboutPage::Subtitle() const {
  return u"Version and info";
}

std::vector<std::u16string> AboutPage::Keywords() const {
  return {u"version", u"update", u"info", u"which computer", u"kibaos"};
}

void AboutPage::Build(views::View* parent) {
  const bool dark = IsDarkMode();
  auto* column = static_cast<views::BoxLayoutView*>(parent);

  about_card_ = AddCard(column, u"About this computer");
  product_label_ =
      about_card_->AddChildView(std::make_unique<views::Label>(u"KibaOS"));
  product_label_->SetFontList(gfx::FontList().DeriveWithSizeDelta(2));
  product_label_->SetEnabledColor(TextColor(dark));
  product_label_->SetAutoColorReadabilityEnabled(false);

  const std::u16string version = base::UTF8ToUTF16(
      std::string(version_info::GetVersionNumber()));
  version_label_ = about_card_->AddChildView(
      std::make_unique<views::Label>(u"Version " + version));
  version_label_->SetEnabledColor(MutedTextColor(dark));
  version_label_->SetAutoColorReadabilityEnabled(false);

  description_label_ = AddStatusLabel(
      about_card_, u"A simple desktop for your apps. It starts ready to use, "
                   u"with nothing to set up first.");
  description_label_->SetMaxLines(4);

  // The underlying platform name is only shown under Advanced.
  const std::u16string product = base::UTF8ToUTF16(
      std::string(version_info::GetProductName()));
  if (!product.empty() && product != u"KibaOS") {
    advanced_card_ = AddCard(column, u"Advanced");
    built_on_label_ = advanced_card_->AddChildView(std::make_unique<views::Label>(
        u"Built on " + product + u" version " + version + u"."));
    built_on_label_->SetFontList(gfx::FontList().DeriveWithSizeDelta(-1));
    built_on_label_->SetEnabledColor(MutedTextColor(dark));
    built_on_label_->SetAutoColorReadabilityEnabled(false);
  }
}

void AboutPage::Refresh() {}

void AboutPage::ApplyColors() {
  const bool dark = IsDarkMode();
  for (views::BoxLayoutView* card : {about_card_.get(), advanced_card_.get()}) {
    if (!card) {
      continue;
    }
    card->SetBackground(
        views::CreateRoundedRectBackground(CardColor(dark), kCardRadius));
    if (!card->children().empty()) {
      views::View* first = card->children().front().get();
      if (views::Label* title = static_cast<views::Label*>(first)) {
        title->SetEnabledColor(TextColor(dark));
      }
    }
  }
  if (product_label_) {
    product_label_->SetEnabledColor(TextColor(dark));
  }
  if (version_label_) {
    version_label_->SetEnabledColor(MutedTextColor(dark));
  }
  if (description_label_) {
    description_label_->SetEnabledColor(MutedTextColor(dark));
  }
  if (built_on_label_) {
    built_on_label_->SetEnabledColor(MutedTextColor(dark));
  }
}

}  // namespace kibaos::settings
