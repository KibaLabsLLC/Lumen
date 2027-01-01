// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_STYLE_KIBAOS_THEME_H_
#define ASH_STYLE_KIBAOS_THEME_H_

#include "ash/ash_export.h"
#include "base/containers/span.h"
#include "ui/aura/kibaos_window_effects.h"
#include "ui/color/color_provider_key.h"
#include "ui/gfx/color_palette.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/geometry/rounded_corners_f.h"

namespace gfx {
class Canvas;
}  // namespace gfx

namespace ui {
class ColorProvider;
}  // namespace ui

namespace ash::kibaos {

// The KibaOS design system, modeled on ChromeOS Material 3: white default
// surfaces, neutral grey containers and one blue accent, with large rounded
// corners: 28 px panels, 24 px windows, 20 px cards, 16 px controls and a
// 12 px soft-square taskbar.
//
// The colors here mirror ui/chromeos/styles/cros_ref_colors.json5 and
// cros_palette.json5 and the Material 3 baseline palette. Code that paints its
// own layers should prefer the color provider; these constants exist for the
// compositor-level surfaces (window frames, shields, artwork) that cannot
// resolve a color id.

// Brand colors: Material 3 primary blue (ChromeOS default blue).
ASH_EXPORT inline constexpr SkColor kPrimary = SkColorSetRGB(0x0B, 0x57, 0xD0);
ASH_EXPORT inline constexpr SkColor kPrimaryHover =
    SkColorSetRGB(0x1A, 0x65, 0xD1);
ASH_EXPORT inline constexpr SkColor kPrimaryPressed =
    SkColorSetRGB(0x08, 0x42, 0xA0);
ASH_EXPORT inline constexpr SkColor kOnPrimary = SK_ColorWHITE;

// The navy swatches of the KibaOS color palette.
ASH_EXPORT inline constexpr SkColor kNavyDeep = SkColorSetRGB(0x16, 0x21, 0x4A);
ASH_EXPORT inline constexpr SkColor kNavy = SkColorSetRGB(0x3B, 0x4A, 0x6B);
ASH_EXPORT inline constexpr SkColor kNavySoft = SkColorSetRGB(0x6E, 0x82, 0xA8);
ASH_EXPORT inline constexpr SkColor kNavyMist = SkColorSetRGB(0xC3, 0xD2, 0xE8);

// The sky tints of the KibaOS color palette.
ASH_EXPORT inline constexpr SkColor kSkyStrong = SkColorSetRGB(0x1E, 0x6B, 0xF2);
ASH_EXPORT inline constexpr SkColor kSky = SkColorSetRGB(0x7E, 0xA9, 0xF6);
ASH_EXPORT inline constexpr SkColor kSkySoft = SkColorSetRGB(0xAE, 0xC8, 0xF9);
ASH_EXPORT inline constexpr SkColor kSkyMist = SkColorSetRGB(0xD8, 0xE4, 0xFC);

// The default desktop backdrop: a vertical blue gradient matching the mockup
// landscape when no wallpaper image is present.
ASH_EXPORT inline constexpr SkColor kCanvasTop = SkColorSetRGB(0x8F, 0xBA, 0xFF);
ASH_EXPORT inline constexpr SkColor kCanvasBottom =
    SkColorSetRGB(0x1E, 0x4C, 0x9E);

// Text on KibaOS surfaces: Material 3 on-surface and on-surface-variant.
ASH_EXPORT inline constexpr SkColor kTextPrimary = SkColorSetRGB(0x1F, 0x1F, 0x1F);
ASH_EXPORT inline constexpr SkColor kTextSecondary =
    SkColorSetRGB(0x44, 0x47, 0x46);

// One-pixel hairline used for window and card outlines.
ASH_EXPORT inline constexpr SkColor kHairline =
    SkColorSetARGB(0x1F, 0x1F, 0x1F, 0x1F);

// Liquid Shell palette: frosted glass surfaces in the default light scheme.
// Every desktop widget paints a translucent white glass with a soft blue-grey
// tint, a bright rim and a single blue accent. The layer behind the widget is
// blurred by the compositor, so the wallpaper reads through every surface.
// The kMockup prefix is kept because the widget code already uses these names.
ASH_EXPORT inline constexpr SkColor kMockupIsland = SkColorSetARGB(0xCC, 0xFF, 0xFF, 0xFF);
ASH_EXPORT inline constexpr SkColor kMockupPanel =
    SkColorSetARGB(0xB8, 0xFF, 0xFF, 0xFF);
ASH_EXPORT inline constexpr SkColor kMockupGlass =
    SkColorSetARGB(0xCC, 0xFF, 0xFF, 0xFF);
ASH_EXPORT inline constexpr SkColor kMockupGlassBorder =
    SkColorSetARGB(0x99, 0xB8, 0xC2, 0xD1);
ASH_EXPORT inline constexpr SkColor kMockupTile =
    SkColorSetARGB(0x99, 0xE9, 0xEE, 0xF6);
ASH_EXPORT inline constexpr SkColor kMockupActive = kPrimary;
ASH_EXPORT inline constexpr SkColor kMockupAccent = kPrimary;
ASH_EXPORT inline constexpr SkColor kMockupText = kTextPrimary;
ASH_EXPORT inline constexpr SkColor kMockupTextMuted =
    SkColorSetRGB(0x5F, 0x63, 0x68);
ASH_EXPORT inline constexpr SkColor kMockupLogoCircle = SK_ColorWHITE;

// Dark-mode counterparts of the kMockup* colors. Widgets that paint their own
// layers (dock, title bar, control center, Settings) pick one of each pair with
// the helpers below, so every surface stays the same in light and dark mode.
// The values match the dark surfaces in ash/style/kibaos_theme.cc: an opaque
// dark panel, charcoal containers, light text and a brighter blue accent.
ASH_EXPORT inline constexpr SkColor kMockupIslandDark =
    SkColorSetARGB(0xC4, 0x1E, 0x1F, 0x22);
ASH_EXPORT inline constexpr SkColor kMockupPanelDark =
    SkColorSetARGB(0xB8, 0x1E, 0x1F, 0x22);
ASH_EXPORT inline constexpr SkColor kMockupGlassDark =
    SkColorSetARGB(0xC4, 0x1E, 0x1F, 0x22);
ASH_EXPORT inline constexpr SkColor kMockupGlassBorderDark =
    SkColorSetARGB(0x66, 0xFF, 0xFF, 0xFF);
ASH_EXPORT inline constexpr SkColor kMockupTileDark =
    SkColorSetARGB(0x99, 0x28, 0x2A, 0x30);
// Active controls keep the primary blue fill and the white glyph in both modes.
ASH_EXPORT inline constexpr SkColor kMockupActiveDark = kPrimary;
ASH_EXPORT inline constexpr SkColor kMockupAccentDark =
    SkColorSetRGB(0x8F, 0xB4, 0xFF);
ASH_EXPORT inline constexpr SkColor kMockupTextDark =
    SkColorSetRGB(0xE6, 0xE6, 0xE6);
ASH_EXPORT inline constexpr SkColor kMockupTextMutedDark =
    SkColorSetRGB(0xA8, 0xAD, 0xB5);
ASH_EXPORT inline constexpr SkColor kMockupTrackDark =
    SkColorSetRGB(0x34, 0x37, 0x3D);

// Specular light and soft shade for the liquid glass look. The highlight is
// near-white in both modes; the shade is a cool blue-grey in light mode and a
// deep navy in dark mode.
ASH_EXPORT inline constexpr SkColor kMockupGlassHighlight =
    SkColorSetARGB(0x73, 0xFF, 0xFF, 0xFF);
ASH_EXPORT inline constexpr SkColor kMockupGlassHighlightDark =
    SkColorSetARGB(0x2E, 0xFF, 0xFF, 0xFF);
ASH_EXPORT inline constexpr SkColor kMockupGlassShade =
    SkColorSetARGB(0x1F, 0x4A, 0x6B, 0xA8);
ASH_EXPORT inline constexpr SkColor kMockupGlassShadeDark =
    SkColorSetARGB(0x40, 0x08, 0x10, 0x20);

// Pairs: return the light or the dark color for `dark`. Widgets that paint their
// own layers use these instead of hardcoding either scheme.
ASH_EXPORT inline constexpr SkColor MockupPanel(bool dark) {
  return dark ? kMockupPanelDark : kMockupPanel;
}
ASH_EXPORT inline constexpr SkColor MockupGlassBorder(bool dark) {
  return dark ? kMockupGlassBorderDark : kMockupGlassBorder;
}
ASH_EXPORT inline constexpr SkColor MockupTile(bool dark) {
  return dark ? kMockupTileDark : kMockupTile;
}
ASH_EXPORT inline constexpr SkColor MockupActive(bool dark) {
  return dark ? kMockupActiveDark : kMockupActive;
}
ASH_EXPORT inline constexpr SkColor MockupAccent(bool dark) {
  return dark ? kMockupAccentDark : kMockupAccent;
}
ASH_EXPORT inline constexpr SkColor MockupText(bool dark) {
  return dark ? kMockupTextDark : kMockupText;
}
ASH_EXPORT inline constexpr SkColor MockupTextMuted(bool dark) {
  return dark ? kMockupTextMutedDark : kMockupTextMuted;
}
ASH_EXPORT inline constexpr SkColor MockupGlassHighlightColor(bool dark) {
  return dark ? kMockupGlassHighlightDark : kMockupGlassHighlight;
}
ASH_EXPORT inline constexpr SkColor MockupGlassShadeColor(bool dark) {
  return dark ? kMockupGlassShadeDark : kMockupGlassShade;
}

// Paints the shared KibaOS liquid glass surface: a vertical frosted gradient,
// a bright top sheen, a soft shade at the bottom and a glass rim. Widgets call
// this for their outer panel so every surface has the same material. The
// widget's layer carries the backdrop blur that frosts what is behind it.
ASH_EXPORT void PaintKibaGlass(gfx::Canvas* canvas,
                               const gfx::RectF& rect,
                               float corner_radius,
                               bool dark);

// Metrics. KibaOS uses one rounded ChromeOS radius scale: 24 px for windows,
// 28 px for panels, 20 px for cards and menus, 16 px for controls, and a
// soft-square 12 px taskbar that stretches border to border.
ASH_EXPORT inline constexpr int kWindowCornerRadius = 24;
ASH_EXPORT inline constexpr int kPanelCornerRadius = 28;
ASH_EXPORT inline constexpr int kCardCornerRadius = 20;
ASH_EXPORT inline constexpr int kControlCornerRadius = 16;
ASH_EXPORT inline constexpr int kTaskbarCornerRadius = 12;

// Window frame metrics.
ASH_EXPORT inline constexpr int kWindowHeaderHeight = 48;
ASH_EXPORT inline constexpr int kWindowControlSize = 32;
ASH_EXPORT inline constexpr int kWindowHeaderInset = 12;

// The surface model: KibaOS is flat opaque surfaces. Every surface paints its
// own solid fill, and the layer it belongs to decides its radius and elevation:
// the base layer carries windows and the taskbar, the raised layer carries
// cards, menus and the shelf navigation controls, and the overlay layer carries
// dialogs and trays.
//
// The radius and opacity of a layer live in ui/aura/kibaos_window_effects.h so
// the compositor and the UI cannot drift apart; these helpers expose them to
// Ash code that paints its own surface color or applies its own window style.
ASH_EXPORT aura::kibaos::SurfaceStyle SurfaceStyleFor(
    aura::kibaos::SurfaceLayer layer);

// The opaque surface color painted for `layer`.
ASH_EXPORT SkColor SurfaceColor(aura::kibaos::SurfaceLayer layer, bool dark);

ASH_EXPORT inline constexpr float kBackdropBlurQuality = 0.33f;

// The number of accent colors in the KibaOS color palette.
ASH_EXPORT inline constexpr size_t kAccentColorCount = 8;

// The eight accent dots of the KibaOS color palette, in palette order.
ASH_EXPORT base::span<const SkColor> AccentColors();

// Returns the accent color at `index`, wrapping around the palette.
ASH_EXPORT SkColor GetAccentColor(size_t index);

// The corner radii applied to a KibaOS window.
ASH_EXPORT gfx::RoundedCornersF WindowRoundedCorners();

// Adds the KibaOS surface and glass colors on top of the stock Ash mixers.
// Must be added after `AddAshColorMixer()`'s own recipes so that the KibaOS
// values win.
ASH_EXPORT void AddKibaosColorMixer(ui::ColorProvider* provider,
                                    const ui::ColorProviderKey& key);

}  // namespace ash::kibaos

#endif  // ASH_STYLE_KIBAOS_THEME_H_
