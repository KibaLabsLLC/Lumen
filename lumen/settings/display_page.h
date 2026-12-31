// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_SETTINGS_DISPLAY_PAGE_H_
#define LUMEN_SETTINGS_DISPLAY_PAGE_H_

#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "lumen/settings/settings_page.h"
#include "ui/views/controls/button/toggle_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/box_layout_view.h"

namespace kibaos::settings {

class GlyphView;

// Display: the connected screens, Night Light and (under Advanced) mirroring.
class DisplayPage : public SettingsPage {
 public:
  DisplayPage();
  ~DisplayPage() override;

  // SettingsPage:
  std::u16string Title() const override;
  std::u16string Subtitle() const override;
  std::vector<std::u16string> Keywords() const override;
  void Build(views::View* parent) override;
  void Refresh() override;
  void ApplyColors() override;

 private:
  void OnNightLightToggle();
  void OnMirrorToggle();

  raw_ptr<views::BoxLayoutView> screens_card_ = nullptr;
  raw_ptr<views::BoxLayoutView> night_light_card_ = nullptr;
  raw_ptr<views::Label> screens_title_label_ = nullptr;
  raw_ptr<views::Label> night_light_title_label_ = nullptr;
  raw_ptr<views::Label> advanced_title_label_ = nullptr;
  raw_ptr<views::Label> night_light_row_label_ = nullptr;
  raw_ptr<views::Label> mirror_row_label_ = nullptr;
  raw_ptr<GlyphView> screen_glyph_ = nullptr;
  raw_ptr<GlyphView> sun_glyph_ = nullptr;
  raw_ptr<GlyphView> mirror_glyph_ = nullptr;

  // The list of connected screens and how each one is set up.
  raw_ptr<views::Label> display_status_ = nullptr;
  // One plain line about what Night Light does and its current state.
  raw_ptr<views::Label> night_light_status_ = nullptr;
  raw_ptr<views::ToggleButton> night_light_toggle_ = nullptr;
  // The Advanced card holds the mirroring row and is hidden when only one
  // screen is connected.
  raw_ptr<views::BoxLayoutView> advanced_card_ = nullptr;
  raw_ptr<views::BoxLayoutView> mirror_row_ = nullptr;
  raw_ptr<views::ToggleButton> mirror_toggle_ = nullptr;
  raw_ptr<views::Label> mirror_status_ = nullptr;
  base::WeakPtrFactory<DisplayPage> weak_factory_{this};
};

}  // namespace kibaos::settings

#endif  // LUMEN_SETTINGS_DISPLAY_PAGE_H_
