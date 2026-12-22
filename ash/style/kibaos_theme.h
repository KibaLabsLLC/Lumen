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
#include "ui/gfx/geometry/rounded_corners_f.h"

namespace ui {
class ColorProvider;
}  // namespace ui

namespace ash::kibaos {

// The KibaOS design system: a single royal-blue seed ("Kiba Blue"), cool
// navy-tinted neutrals, a corporate-flat surface language and one radius
// scale: 24 px panels and windows, 20 px cards and menus, 16 px controls and
// a 12 px soft-square taskbar.
//
// The colors here mirror ui/chromeos/styles/cros_ref_colors.json5 and
// cros_palette.json5. Code that paints its own layers should prefer the color
// provider; these constants exist for the compositor-level surfaces (window
// frames, shields, artwork) that cannot resolve a color id.

// Brand colors.
ASH_EXPORT inline constexpr SkColor kPrimary = SkColorSetRGB(0x0B, 0x5B, 0xE6);
ASH_EXPORT inline constexpr SkColor kPrimaryHover =
    SkColorSetRGB(0x1E, 0x6B, 0xF2);
ASH_EXPORT inline constexpr SkColor kPrimaryPressed =
    SkColorSetRGB(0x08, 0x47, 0xB8);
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

// Text on KibaOS surfaces.
ASH_EXPORT inline constexpr SkColor kTextPrimary = SkColorSetRGB(0x0F, 0x1B, 0x33);
ASH_EXPORT inline constexpr SkColor kTextSecondary =
    SkColorSetRGB(0x5B, 0x6B, 0x85);

// One-pixel hairline used for window and card outlines.
ASH_EXPORT inline constexpr SkColor kHairline =
    SkColorSetARGB(0x1F, 0x0F, 0x1B, 0x33);

// Liquid Shell mockup palette: the blue glass surfaces of the KibaOS desktop.
// Every widget paints these same colors so the island, control center, logo
// and dock read as one glass family over the blue landscape wallpaper.
ASH_EXPORT inline constexpr SkColor kMockupIsland = SkColorSetARGB(0xF2, 0x10, 0x26, 0x5C);
ASH_EXPORT inline constexpr SkColor kMockupPanel = SkColorSetARGB(0x8C, 0x2B, 0x59, 0xB5);
ASH_EXPORT inline constexpr SkColor kMockupGlass = SkColorSetARGB(0xB0, 0x2A, 0x58, 0xAE);
ASH_EXPORT inline constexpr SkColor kMockupGlassBorder =
    SkColorSetARGB(0x66, 0xC7, 0xE3, 0xFF);
ASH_EXPORT inline constexpr SkColor kMockupTile = SkColorSetARGB(0x99, 0x1B, 0x3D, 0x82);
ASH_EXPORT inline constexpr SkColor kMockupActive = SkColorSetRGB(0x3B, 0xA7, 0xFF);
ASH_EXPORT inline constexpr SkColor kMockupAccent = SkColorSetRGB(0x44, 0xB8, 0xFF);
ASH_EXPORT inline constexpr SkColor kMockupText = SK_ColorWHITE;
ASH_EXPORT inline constexpr SkColor kMockupTextMuted =
    SkColorSetRGB(0xCF, 0xE2, 0xFF);
ASH_EXPORT inline constexpr SkColor kMockupLogoCircle =
    SkColorSetARGB(0xE6, 0xCB, 0xDF, 0xFF);

// Metrics. KibaOS uses one radius scale: 24 px for windows, 28 px for glass
// panels, 20 px for cards and menus, 16 px for controls, and a soft-square
// 12 px taskbar that stretches border to border.
ASH_EXPORT inline constexpr int kWindowCornerRadius = 24;
ASH_EXPORT inline constexpr int kPanelCornerRadius = 28;
ASH_EXPORT inline constexpr int kCardCornerRadius = 20;
ASH_EXPORT inline constexpr int kControlCornerRadius = 16;
ASH_EXPORT inline constexpr int kTaskbarCornerRadius = 12;

// Window frame metrics.
ASH_EXPORT inline constexpr int kWindowHeaderHeight = 48;
ASH_EXPORT inline constexpr int kWindowControlSize = 32;
ASH_EXPORT inline constexpr int kWindowHeaderInset = 12;

// The surface model: KibaOS is layered glass. Every surface is a translucent
// sheet over what is behind it, and the layer it belongs to decides how much
// shows through: the base layer carries windows and the taskbar, the raised
// layer carries cards, menus and the shelf navigation controls, and the overlay
// layer carries dialogs and trays.
//
// The alpha, blur and radius of a layer live in ui/aura/kibaos_window_effects.h
// so the compositor and the UI cannot drift apart; these helpers expose them to
// Ash code that paints its own surface color or applies its own window style.
ASH_EXPORT aura::kibaos::SurfaceStyle SurfaceStyleFor(
    aura::kibaos::SurfaceLayer layer);

// The surface color painted for `layer` with the layer's alpha baked in, so a
// view filled with it lets the blurred backdrop through.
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
