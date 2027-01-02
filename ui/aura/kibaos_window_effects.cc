// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ui/aura/kibaos_window_effects.h"

#include <algorithm>

#include "ui/aura/window.h"
#include "ui/compositor/layer.h"
#include "ui/gfx/geometry/rounded_corners_f.h"

namespace aura::kibaos {

namespace {

// At or above this alpha a KibaOS surface is fully opaque.
constexpr float kOpaqueSurfaceAlpha = 0.995f;

// Per-layer surface metrics. KibaOS surfaces are frosted liquid glass sheets.
// The base is the clearest so the wallpaper shows through the taskbar, raised
// cards add a little more tint, and overlays add the most so text stays crisp.
constexpr float kBaseSurfaceAlpha = 0.42f;
constexpr float kRaisedSurfaceAlpha = 0.50f;
constexpr float kOverlaySurfaceAlpha = 0.58f;

// Backdrop blur is off on the LDE software GL path: a blurred backdrop layer
// makes the whole shell frame render black after the shell surface maps.
// The translucent glass tint and the clear alpha still give the glass look.
constexpr float kBaseBackdropBlurSigma = 0.0f;
constexpr float kRaisedBackdropBlurSigma = 0.0f;
constexpr float kOverlayBackdropBlurSigma = 0.0f;

// Fraction of the full blur resolution used for the backdrop. Kept at the
// value the compositor has always handled well; a higher value renders a black
// frame on software GL.
constexpr float kBackdropBlurQuality = 0.33f;

// Cards and navigation controls sit inside a base surface, so they take the
// card radius; dialogs and quick settings panels take the 28 px panel radius.
constexpr float kRaisedCornerRadius = 20.0f;
constexpr float kOverlayCornerRadius = 28.0f;

// Backdrop blur is driven by the style, so a reused window that switches to a
// different surface style also switches its blur radius.

}  // namespace

SurfaceStyle SurfaceStyleForLayer(SurfaceLayer layer) {
  SurfaceStyle style;
  switch (layer) {
    case SurfaceLayer::kBase:
      style.corner_radius = kWindowCornerRadius;
      style.surface_alpha = kBaseSurfaceAlpha;
      style.backdrop_blur_sigma = kBaseBackdropBlurSigma;
      style.backdrop_blur_quality = kBackdropBlurQuality;
      break;
    case SurfaceLayer::kRaised:
      style.corner_radius = kRaisedCornerRadius;
      style.surface_alpha = kRaisedSurfaceAlpha;
      style.backdrop_blur_sigma = kRaisedBackdropBlurSigma;
      style.backdrop_blur_quality = kBackdropBlurQuality;
      break;
    case SurfaceLayer::kOverlay:
      style.corner_radius = kOverlayCornerRadius;
      style.surface_alpha = kOverlaySurfaceAlpha;
      style.backdrop_blur_sigma = kOverlayBackdropBlurSigma;
      style.backdrop_blur_quality = kBackdropBlurQuality;
      break;
  }
  return style;
}

void ApplySurfaceStyle(Window* window, const SurfaceStyle& style) {
  // A missing window has nothing to style; callers during shutdown may pass
  // one, and the desktop must not crash for that.
  if (!window) {
    return;
  }

  ui::Layer* layer = window->layer();
  if (!layer) {
    return;
  }

  const float corner_radius = std::max(0.0f, style.corner_radius);
  const bool translucent = style.surface_alpha < kOpaqueSurfaceAlpha;

  layer->SetRoundedCornerRadius(gfx::RoundedCornersF(corner_radius));
  // `SetTransparent()` keeps the layer in sync with `Window::transparent()` and
  // makes the compositor blend the window over what is behind it.
  window->SetTransparent(translucent);

  // Backdrop blur frosts whatever sits behind the glass surface.
  const float blur_sigma = std::max(0.0f, style.backdrop_blur_sigma);
  layer->SetBackgroundBlur(blur_sigma);
  if (blur_sigma > 0.0f) {
    layer->SetBackdropFilterQuality(style.backdrop_blur_quality);
  }
}

}  // namespace aura::kibaos
