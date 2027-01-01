// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/style/kibaos_theme.h"

#include <algorithm>
#include <array>

#include "ash/constants/ash_features.h"
#include "ash/style/ash_color_id.h"
#include "base/containers/span.h"
#include "base/feature_list.h"
#include "cc/paint/paint_flags.h"
#include "cc/paint/paint_shader.h"
#include "third_party/skia/include/core/SkColor.h"
#include "third_party/skia/include/core/SkPath.h"
#include "third_party/skia/include/core/SkPathBuilder.h"
#include "third_party/skia/include/core/SkPoint.h"
#include "third_party/skia/include/core/SkRRect.h"
#include "third_party/skia/include/core/SkRect.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/rect_f.h"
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

// Surface base hues: frosted glass fills. The layer alpha decides how much of
// the blurred backdrop shows through the tinted glass.
constexpr SkColor kSurfaceLight = SkColorSetRGB(0xFF, 0xFF, 0xFF);
constexpr SkColor kSurfaceDark = SkColorSetRGB(0x1E, 0x1F, 0x22);
constexpr SkColor kSurfaceInactiveLight = SkColorSetRGB(0xF7, 0xF9, 0xFC);
constexpr SkColor kSurfaceInactiveDark = SkColorSetRGB(0x17, 0x18, 0x1B);

// Dialogs share the KibaOS frosted glass surface treatment.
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

void PaintKibaGlass(gfx::Canvas* canvas,
                    const gfx::RectF& rect,
                    float corner_radius,
                    bool dark) {
  if (!canvas || rect.IsEmpty()) {
    return;
  }
  const float radius = std::max(0.0f, corner_radius);
  const float x = rect.x();
  const float y = rect.y();
  const float w = rect.width();
  const float h = rect.height();

  const auto make_linear = [](const SkPoint& p0, const SkPoint& p1,
                              const SkColor4f* colors,
                              const SkScalar* pos,
                              int count) {
    const SkPoint points[2] = {p0, p1};
    return cc::PaintShader::MakeLinearGradient(points, colors, pos, count,
                                               SkTileMode::kClamp);
  };
  const auto make_radial = [](const SkPoint& center, float r,
                              const SkColor4f* colors,
                              const SkScalar* pos,
                              int count) {
    return cc::PaintShader::MakeRadialGradient(
        center, r, colors, pos, count, SkTileMode::kClamp);
  };
  const auto make_vertical = [&](float top, float bottom,
                                 SkColor c0, SkColor c1) {
    const SkColor4f colors[2] = {SkColor4f::FromColor(c0),
                                 SkColor4f::FromColor(c1)};
    return make_linear(SkPoint::Make(x, top), SkPoint::Make(x, bottom),
                       colors, /*pos=*/nullptr, 2);
  };

  // Clear frosted fill: a light top fades into a cooler, deeper glass tone at
  // the bottom, so the blurred wallpaper reads clearly through the sheet.
  const SkColor fill_top = dark ? SkColorSetARGB(0x8F, 0x3A, 0x42, 0x52)
                                : SkColorSetARGB(0x96, 0xFF, 0xFF, 0xFF);
  const SkColor fill_mid = dark ? SkColorSetARGB(0x74, 0x22, 0x27, 0x32)
                                : SkColorSetARGB(0x72, 0xEC, 0xF3, 0xFF);
  const SkColor fill_bottom = dark ? SkColorSetARGB(0x5E, 0x12, 0x17, 0x24)
                                   : SkColorSetARGB(0x52, 0xDD, 0xE9, 0xFF);
  const SkScalar fill_pos[3] = {0.0f, 0.45f, 1.0f};
  const SkColor4f fill_colors[3] = {SkColor4f::FromColor(fill_top),
                                    SkColor4f::FromColor(fill_mid),
                                    SkColor4f::FromColor(fill_bottom)};
  cc::PaintFlags fill;
  fill.setAntiAlias(true);
  fill.setShader(make_linear(SkPoint::Make(x, y), SkPoint::Make(x, rect.bottom()),
                             fill_colors, fill_pos, 3));
  canvas->DrawRoundRect(rect, radius, fill);

  // Everything organic below is clipped to the rounded glass shape.
  const SkPath clip = SkPath::RRect(
      SkRRect::MakeRectXY(SkRect::MakeXYWH(x, y, w, h), radius, radius));
  canvas->Save();
  canvas->ClipPath(clip, /*do_anti_alias=*/true);

  // Organic caustic: a soft warm highlight pools near the top-left corner,
  // like light bending through the curved edge of a water drop.
  {
    const SkColor glow = dark ? SkColorSetARGB(0x3D, 0xC8, 0xD8, 0xFF)
                              : SkColorSetARGB(0x5C, 0xFF, 0xFF, 0xFF);
    const SkColor4f colors[2] = {SkColor4f::FromColor(glow),
                                 SkColor4f::FromColor(SkColorSetA(glow, 0x00))};
    const SkScalar pos[2] = {0.0f, 1.0f};
    const float r = std::max(h * 2.2f, std::min(w * 0.45f, 260.0f));
    cc::PaintFlags light;
    light.setAntiAlias(true);
    light.setShader(make_radial(SkPoint::Make(x + w * 0.22f, y + h * 0.05f),
                                r, colors, pos, 2));
    canvas->DrawRect(rect, light);
  }

  // Cool bounce light at the bottom-right: the wallpaper reflected through
  // the thick part of the glass.
  {
    const SkColor bounce = dark ? SkColorSetARGB(0x30, 0x8F, 0xB4, 0xFF)
                                : SkColorSetARGB(0x38, 0x7E, 0xA9, 0xF6);
    const SkColor4f colors[2] = {SkColor4f::FromColor(bounce),
                                 SkColor4f::FromColor(SkColorSetA(bounce, 0x00))};
    const SkScalar pos[2] = {0.0f, 1.0f};
    const float r = std::max(h * 1.9f, 200.0f);
    cc::PaintFlags light;
    light.setAntiAlias(true);
    light.setShader(make_radial(SkPoint::Make(x + w * 0.80f, y + h * 1.08f),
                                r, colors, pos, 2));
    canvas->DrawRect(rect, light);
  }

  // Liquid wave sheen: a curved specular band rises across the top and fades
  // out, so the surface looks like a moving liquid skin rather than a flat
  // pane.
  {
    SkPathBuilder wave;
    wave.moveTo(x, y);
    wave.lineTo(x + w, y);
    wave.lineTo(x + w, y + h * 0.36f);
    wave.cubicTo(x + w * 0.74f, y + h * 0.56f, x + w * 0.56f, y + h * 0.20f,
                 x + w * 0.38f, y + h * 0.34f);
    wave.cubicTo(x + w * 0.20f, y + h * 0.48f, x + w * 0.09f, y + h * 0.26f,
                 x, y + h * 0.30f);
    wave.close();
    const SkColor sheen_top = dark ? SkColorSetARGB(0x55, 0xD8, 0xE6, 0xFF)
                                   : SkColorSetARGB(0x66, 0xFF, 0xFF, 0xFF);
    const SkColor sheen_fade = SkColorSetA(sheen_top, 0x00);
    const SkColor4f colors[2] = {SkColor4f::FromColor(sheen_top),
                                 SkColor4f::FromColor(sheen_fade)};
    const SkScalar pos[2] = {0.0f, 1.0f};
    cc::PaintFlags sheen;
    sheen.setAntiAlias(true);
    sheen.setShader(make_linear(SkPoint::Make(x, y),
                                SkPoint::Make(x, y + h * 0.55f), colors, pos,
                                2));
    canvas->DrawPath(wave.detach(), sheen);
  }

  // Soft shade along the bottom edge gives the glass weight and depth.
  {
    const SkColor shade_color = MockupGlassShadeColor(dark);
    cc::PaintFlags shade;
    shade.setAntiAlias(true);
    shade.setShader(make_vertical(y + h * 0.62f, rect.bottom(),
                                  SkColorSetA(shade_color, 0x00), shade_color));
    canvas->DrawRect(rect, shade);
  }
  canvas->Restore();

  // Polished glass rim: bright along the top, clear in the middle and a faint
  // blue bounce at the bottom, like the edge of a curved water bead.
  {
    const SkColor rim_top = dark ? SkColorSetARGB(0x8A, 0xFF, 0xFF, 0xFF)
                                 : SkColorSetARGB(0xB8, 0xFF, 0xFF, 0xFF);
    const SkColor rim_mid = SkColorSetA(rim_top, 0x1A);
    const SkColor rim_bottom = dark ? SkColorSetARGB(0x40, 0x8F, 0xB4, 0xFF)
                                    : SkColorSetARGB(0x59, 0x7E, 0xA9, 0xF6);
    const SkColor4f rim_colors[3] = {SkColor4f::FromColor(rim_top),
                                     SkColor4f::FromColor(rim_mid),
                                     SkColor4f::FromColor(rim_bottom)};
    const SkScalar rim_pos[3] = {0.0f, 0.5f, 1.0f};
    cc::PaintFlags rim;
    rim.setAntiAlias(true);
    rim.setStyle(cc::PaintFlags::kStroke_Style);
    rim.setStrokeWidth(1.5f);
    rim.setShader(make_linear(SkPoint::Make(x, y), SkPoint::Make(x, rect.bottom()),
                              rim_colors, rim_pos, 3));
    canvas->DrawRoundRect(
        gfx::RectF(x + 0.75f, y + 0.75f, std::max(0.0f, w - 1.5f),
                   std::max(0.0f, h - 1.5f)),
        std::max(0.0f, radius - 0.75f), rim);
  }

  // Hairline outer edge separates the glass from a bright background.
  cc::PaintFlags outline;
  outline.setAntiAlias(true);
  outline.setStyle(cc::PaintFlags::kStroke_Style);
  outline.setStrokeWidth(1.0f);
  outline.setColor(MockupGlassBorder(dark));
  canvas->DrawRoundRect(rect, radius, outline);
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
