// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/settings/settings_common.h"

#include <utility>

#include "ash/shell.h"
#include "ash/style/dark_light_mode_controller_impl.h"
#include "ash/style/switch.h"
#include "ash/system/kibaos/kiba_icon_theme.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/views/background.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/layout/box_layout_view.h"

namespace kibaos::settings {

namespace {

// Solid card fill: settings cards are opaque like every other KibaOS surface.
constexpr SkColor kCardLight = SkColorSetRGB(0xF1, 0xF4, 0xF9);
constexpr SkColor kControlOffLight = SkColorSetRGB(0xE1, 0xE5, 0xEA);
// Matches the theme mixer's dark off-track value (kColorToggleButtonTrackOff
// in ash/style/kibaos_theme.cc); it is not a named token.
constexpr SkColor kControlOffDark = SkColorSetRGB(0x37, 0x39, 0x3E);

}  // namespace

SkColor SurfaceColor(bool dark) {
  return dark ? ash::kibaos::kMockupPanelDark : ash::kibaos::kMockupPanel;
}

SkColor CardColor(bool dark) {
  return dark ? ash::kibaos::kMockupTileDark : kCardLight;
}

SkColor TextColor(bool dark) {
  return dark ? ash::kibaos::kMockupTextDark : ash::kibaos::kMockupText;
}

SkColor MutedTextColor(bool dark) {
  return dark ? ash::kibaos::kMockupTextMutedDark
              : ash::kibaos::kMockupTextMuted;
}

SkColor AccentTextColor(bool dark) {
  return dark ? ash::kibaos::kMockupAccentDark : ash::kibaos::kPrimary;
}

SkColor ControlOffColor(bool dark) {
  return dark ? kControlOffDark : kControlOffLight;
}

SkColor SelectedRowColor(bool dark) {
  return dark ? SkColorSetA(ash::kibaos::kMockupAccentDark, 0x3D)
              : SkColorSetA(ash::kibaos::kPrimary, 0x1F);
}

SkColor SidebarColor(bool dark) {
  return dark ? SkColorSetRGB(0x17, 0x18, 0x1B)
              : SkColorSetRGB(0xF7, 0xF9, 0xFC);
}

gfx::ImageSkia LoadSidebarIcon(std::string_view name) {
  gfx::ImageSkia icon = ash::kibaos::GetKibaThemedIcon(name);
  if (icon.isNull() || icon.width() < 16 || icon.height() < 16 ||
      icon.width() > 512 || icon.height() > 512) {
    return gfx::ImageSkia();
  }
  return icon;
}

bool IsDarkMode() {
  if (!ash::Shell::HasInstance()) {
    return false;
  }
  ash::DarkLightModeControllerImpl* controller =
      ash::DarkLightModeControllerImpl::Get();
  return controller && ash::Shell::Get()->session_controller() &&
         controller->IsDarkModeEnabled();
}

views::BoxLayoutView* AddCard(views::BoxLayoutView* column,
                              const std::u16string& title) {
  const bool dark = IsDarkMode();
  auto* card = column->AddChildView(std::make_unique<views::BoxLayoutView>());
  card->SetOrientation(views::BoxLayout::Orientation::kVertical);
  card->SetInsideBorderInsets(gfx::Insets(kCardPadding));
  card->SetBetweenChildSpacing(kCardSpacing);
  card->SetCrossAxisAlignment(views::LayoutAlignment::kStretch);
  card->SetBackground(
      views::CreateRoundedRectBackground(CardColor(dark), kCardRadius));

  auto* title_label = card->AddChildView(std::make_unique<views::Label>(title));
  title_label->SetFontList(gfx::FontList().DeriveWithSizeDelta(2));
  title_label->SetEnabledColor(TextColor(dark));
  title_label->SetAutoColorReadabilityEnabled(false);
  return card;
}

views::Label* AddStatusLabel(views::BoxLayoutView* card,
                             const std::u16string& text) {
  const bool dark = IsDarkMode();
  auto* label = card->AddChildView(std::make_unique<views::Label>(text));
  label->SetFontList(gfx::FontList().DeriveWithSizeDelta(-1));
  label->SetEnabledColor(MutedTextColor(dark));
  label->SetAutoColorReadabilityEnabled(false);
  label->SetMultiLine(true);
  label->SetMaxLines(6);
  return label;
}

views::BoxLayoutView* AddRow(views::BoxLayoutView* card,
                             const std::u16string& label_text) {
  const bool dark = IsDarkMode();
  auto* row = card->AddChildView(std::make_unique<views::BoxLayoutView>());
  row->SetOrientation(views::BoxLayout::Orientation::kHorizontal);
  row->SetCrossAxisAlignment(views::LayoutAlignment::kCenter);
  row->SetBetweenChildSpacing(kRowSpacing);

  auto* label = row->AddChildView(std::make_unique<views::Label>(label_text));
  label->SetEnabledColor(TextColor(dark));
  label->SetAutoColorReadabilityEnabled(false);
  row->SetFlexForView(label, 1);
  return row;
}

ash::Switch* AddToggle(views::BoxLayoutView* row,
                       const std::u16string& accessible_name,
                       views::Button::PressedCallback callback) {
  const bool dark = IsDarkMode();
  auto* toggle =
      row->AddChildView(std::make_unique<ash::Switch>(std::move(callback)));
  toggle->SetThumbOnColor(SK_ColorWHITE);
  toggle->SetThumbOffColor(SK_ColorWHITE);
  toggle->SetTrackOnColor(kAccentColor);
  toggle->SetTrackOffColor(ControlOffColor(dark));
  toggle->SetAccessibleName(accessible_name);
  return toggle;
}

}  // namespace kibaos::settings
