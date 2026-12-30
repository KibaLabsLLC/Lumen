// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/style/kibaos_theme.h"

#include <array>

#include "ash/constants/ash_features.h"
#include "ash/style/ash_color_id.h"
#include "base/containers/span.h"
#include "base/feature_list.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/color/color_id.h"
#include "ui/color/color_mixer.h"
#include "ui/color/color_provider.h"
#include "ui/color/color_provider_key.h"
#include "ui/color/color_recipe.h"
#include "ui/gfx/geometry/rounded_corners_f.h"

namespace ash::kibaos {

namespace {

// The accent dots of the KibaOS color palette, left to right.
constexpr std::array<SkColor, kAccentColorCount> kAccentColors = {
    SkColorSetRGB(0x2F, 0x6B, 0xEA),  // Royal blue
    SkColorSetRGB(0x4D, 0x6F, 0xE8),  // Periwinkle
    SkColorSetRGB(0x7A, 0x8B, 0xF0),  // Lilac
    SkColorSetRGB(0x2B, 0xB8, 0xB0),  // Teal
    SkColorSetRGB(0x29, 0xB6, 0xD8),  // Aqua
    SkColorSetRGB(0x39, 0xA9, 0xDC),  // Sky
    SkColorSetRGB(0x2A, 0x93, 0xD4),  // Azure
    SkColorSetRGB(0x0F, 0x7B, 0xC4),  // Deep blue
};

// Surface base hues: ChromeOS Material 3 white default. Every surface is
// opaque and paints one of these solid colors.
constexpr SkColor kSurfaceLight = SkColorSetRGB(0xFF, 0xFF, 0xFF);
constexpr SkColor kSurfaceDark = SkColorSetRGB(0x1E, 0x1F, 0x22);
constexpr SkColor kSurfaceInactiveLight = SkColorSetRGB(0xF7, 0xF9, 0xFC);
constexpr SkColor kSurfaceInactiveDark = SkColorSetRGB(0x17, 0x18, 0x1B);

// Dialogs share the flat, opaque KibaOS surface treatment.
constexpr SkColor kDialogSurfaceLight = SkColorSetRGB(0xFF, 0xFF, 0xFF);
constexpr SkColor kDialogSurfaceDark = SkColorSetRGB(0x1E, 0x1F, 0x22);

// Menus keep a slightly cooler white than panels so labels stay readable.
constexpr SkColor kMenuSurfaceLight = SkColorSetRGB(0xFF, 0xFF, 0xFF);
constexpr SkColor kMenuSurfaceDark = SkColorSetRGB(0x23, 0x24, 0x28);

constexpr SkColor kTooltipBackground = SkColorSetRGB(0x16, 0x21, 0x4A);
constexpr SkColor kTooltipForeground = SkColorSetRGB(0xEC, 0xF3, 0xFE);

// KibaOS shadows are wide and navy instead of neutral black.
constexpr SkColor kShadowAmbient = SkColorSetARGB(0x1A, 0x1E, 0x28, 0x3C);
constexpr SkColor kShadowKey = SkColorSetARGB(0x33, 0x1E, 0x28, 0x3C);

bool IsDarkMode(const ui::ColorProviderKey& key) {
  return key.color_mode == ui::ColorProviderKey::ColorMode::kDark;
}

// The alpha byte of `layer`'s surface. Every layer is opaque, so this is 255.
int SurfaceAlphaByte(aura::kibaos::SurfaceLayer layer) {
  const float alpha = aura::kibaos::SurfaceStyleForLayer(layer).surface_alpha;
  return static_cast<int>(alpha * 255.0f + 0.5f);
}

}  // namespace

base::span<const SkColor> AccentColors() {
  return kAccentColors;
}

SkColor GetAccentColor(size_t index) {
  return kAccentColors[index % kAccentColors.size()];
}

gfx::RoundedCornersF WindowRoundedCorners() {
  return gfx::RoundedCornersF(kWindowCornerRadius);
}

aura::kibaos::SurfaceStyle SurfaceStyleFor(aura::kibaos::SurfaceLayer layer) {
  aura::kibaos::SurfaceStyle style = aura::kibaos::SurfaceStyleForLayer(layer);
  // The KibaOS radius scale follows what a sheet is rather than which layer it
  // is on: windows and panels take the window radius, cards and the navigation
  // controls the card radius.
  switch (layer) {
    case aura::kibaos::SurfaceLayer::kBase:
      style.corner_radius = kWindowCornerRadius;
      break;
    case aura::kibaos::SurfaceLayer::kRaised:
      style.corner_radius = kCardCornerRadius;
      break;
    case aura::kibaos::SurfaceLayer::kOverlay:
      style.corner_radius = kPanelCornerRadius;
      break;
  }
  return style;
}

SkColor SurfaceColor(aura::kibaos::SurfaceLayer layer, bool dark) {
  const SkColor base = dark ? kSurfaceDark : kSurfaceLight;
  return SkColorSetA(base, SurfaceAlphaByte(layer));
}

void AddKibaosColorMixer(ui::ColorProvider* provider,
                         const ui::ColorProviderKey& key) {
  ui::ColorMixer& mixer = provider->AddMixer();
  const bool dark = IsDarkMode(key);

  // Window frames and other floating surfaces are opaque KibaOS sheets, white
  // in the default light theme. A user-selected custom theme owns the frame
  // colors, so only apply the KibaOS frame when there is no custom theme.
  if (!key.custom_theme) {
    mixer[ui::kColorFrameActive] = {
        SurfaceColor(aura::kibaos::SurfaceLayer::kBase, dark)};
    mixer[ui::kColorFrameInactive] = {
        SkColorSetA(dark ? kSurfaceInactiveDark : kSurfaceInactiveLight,
                    SurfaceAlphaByte(aura::kibaos::SurfaceLayer::kBase))};
  }
  // Dialogs and menus are opaque white sheets over the base surface.
  mixer[kColorAshKibaosDialogBackgroundColor] = {
      SkColorSetA(dark ? kDialogSurfaceDark : kDialogSurfaceLight,
                  SurfaceAlphaByte(aura::kibaos::SurfaceLayer::kOverlay))};
  mixer[ui::kColorAshSystemUIMenuBackground] = {
      SkColorSetA(dark ? kMenuSurfaceDark : kMenuSurfaceLight,
                  SurfaceAlphaByte(aura::kibaos::SurfaceLayer::kRaised))};
  // Menu rows use the primary container selection fill.
  const SkColor menu_selection =
      dark ? SkColorSetA(SkColorSetRGB(0xA8, 0xC7, 0xFF), 0x3D)
           : SkColorSetA(kPrimary, 0x3D);
  mixer[ui::kColorAshSystemUIMenuItemBackgroundSelected] = {menu_selection};
  mixer[ui::kColorMenuItemBackgroundSelected] = {menu_selection};
  mixer[kColorAshWindowHeaderStrokeColor] = {kHairline};

  // Text and icons on the specialized surfaces.
  mixer[ui::kColorTooltipBackground] = {kTooltipBackground};
  mixer[ui::kColorTooltipForeground] = {kTooltipForeground};

  // Prominent controls use the Material 3 primary blue. Off switches are the
  // soft grey container track with a white knob.
  mixer[ui::kColorToggleButtonTrackOn] = {kPrimary};
  mixer[ui::kColorToggleButtonTrackOff] = {
      dark ? SkColorSetRGB(0x37, 0x39, 0x3E)
           : SkColorSetRGB(0xE1, 0xE5, 0xEA)};
  mixer[ui::kColorToggleButtonThumbOn] = {SK_ColorWHITE};
  mixer[ui::kColorToggleButtonThumbOff] = {SK_ColorWHITE};
  mixer[ui::kColorRadioButtonForegroundChecked] = {kPrimary};
  mixer[kColorAshFolderItemCountBackgroundColor] = {kPrimary};
  mixer[kColorAshMultiSelectTextColor] = {kPrimary};

  // Elevation shadows, tinted with the KibaOS navy.
  mixer[ui::kColorShadowValueAmbientShadowElevationFour] = {kShadowAmbient};
  mixer[ui::kColorShadowValueAmbientShadowElevationTwelve] = {kShadowAmbient};
  mixer[ui::kColorShadowValueAmbientShadowElevationTwentyFour] = {
      kShadowAmbient};
  mixer[ui::kColorShadowValueKeyShadowElevationFour] = {kShadowKey};
  mixer[ui::kColorShadowValueKeyShadowElevationTwelve] = {kShadowKey};
  mixer[ui::kColorShadowValueKeyShadowElevationTwentyFour] = {kShadowKey};
}

}  // namespace ash::kibaos
