// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_SETTINGS_SETTINGS_COMMON_H_
#define LUMEN_SETTINGS_SETTINGS_COMMON_H_

#include <string>
#include <string_view>

#include "ash/style/kibaos_theme.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/views/controls/button/button.h"
#include "ui/views/view.h"

namespace ash {
class Switch;
}  // namespace ash

namespace views {
class BoxLayoutView;
class Label;
}  // namespace views

namespace kibaos::settings {

// Shared layout metrics of the Settings window.
inline constexpr int kWindowWidth = 880;
inline constexpr int kWindowHeight = 700;
inline constexpr int kOuterPadding = 24;
inline constexpr int kColumnSpacing = 18;
inline constexpr int kSidebarWidth = 208;
inline constexpr int kCardPadding = 14;
inline constexpr int kCardSpacing = 8;
inline constexpr int kRowSpacing = 12;
inline constexpr int kNavRowHeight = 40;
inline constexpr int kNavIconSize = 18;
inline constexpr float kWindowRadius = ash::kibaos::kPanelCornerRadius;
// Cards use the theme card radius; nav rows and the search field use the
// smaller control radius.
inline constexpr float kCardRadius = ash::kibaos::kCardCornerRadius;
inline constexpr float kRowRadius = ash::kibaos::kControlCornerRadius;

// Material 3 surfaces: a white panel, soft grey cards, dark text and one blue
// accent. The card, text and accent colors follow the active light or dark
// color mode; every page reads them through these helpers.
SkColor SurfaceColor(bool dark);
SkColor CardColor(bool dark);
SkColor TextColor(bool dark);
SkColor MutedTextColor(bool dark);
inline constexpr SkColor kAccentColor = ash::kibaos::kPrimary;
// Accent color for text and glyphs on the sidebar or a card. In dark mode the
// primary blue is too dark to read, so the theme's light accent is used.
SkColor AccentTextColor(bool dark);
SkColor ControlOffColor(bool dark);
// Selected sidebar row and the soft sidebar panel behind the page list.
SkColor SelectedRowColor(bool dark);
SkColor SidebarColor(bool dark);

// True when the shell is in dark mode. Safe to call before the shell exists.
bool IsDarkMode();

// Helpers shared by every page. They add one view to |parent| and return it.
// AddCard adds a rounded grouped card with a title and returns the card body.
views::BoxLayoutView* AddCard(views::BoxLayoutView* column,
                              const std::u16string& title);
views::Label* AddStatusLabel(views::BoxLayoutView* card,
                             const std::u16string& text);
views::BoxLayoutView* AddRow(views::BoxLayoutView* card,
                             const std::u16string& label_text);
ash::Switch* AddToggle(views::BoxLayoutView* row,
                       const std::u16string& accessible_name,
                       views::Button::PressedCallback callback);

// Resolves a sidebar icon once, at window build time. Returns a null image
// when the pack has no usable icon; the nav item then paints its own glyph.
gfx::ImageSkia LoadSidebarIcon(std::string_view name);

}  // namespace kibaos::settings

#endif  // LUMEN_SETTINGS_SETTINGS_COMMON_H_
