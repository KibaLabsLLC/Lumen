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

// Per-layer surface metrics. KibaOS surfaces are opaque white ChromeOS
// Material 3 sheets, so every layer uses a full alpha and no blur. The layer a
// surface belongs to only sets its corner radius.
constexpr float kBaseSurfaceAlpha = 1.0f;
constexpr float kRaisedSurfaceAlpha = 1.0f;
constexpr float kOverlaySurfaceAlpha = 1.0f;

constexpr float kBaseBackdropBlurSigma = 0.0f;
constexpr float kRaisedBackdropBlurSigma = 0.0f;
constexpr float kOverlayBackdropBlurSigma = 0.0f;

// Cards and navigation controls sit inside a base surface, so they take the
// card radius; dialogs and quick settings panels take the 28 px panel radius.
constexpr float kRaisedCornerRadius = 20.0f;
constexpr float kOverlayCornerRadius = 28.0f;

// Backdrop blur stays off for every KibaOS surface. ApplySurfaceStyle clears
// any blur a widget may have installed earlier, so a reused window cannot keep
// a glass look.

}  // namespace

SurfaceStyle SurfaceStyleForLayer(SurfaceLayer layer) {
  SurfaceStyle style;
  switch (layer) {
    case SurfaceLayer::kBase:
      style.corner_radius = kWindowCornerRadius;
      style.surface_alpha = kBaseSurfaceAlpha;
      style.backdrop_blur_sigma = kBaseBackdropBlurSigma;
      break;
    case SurfaceLayer::kRaised:
      style.corner_radius = kRaisedCornerRadius;
      style.surface_alpha = kRaisedSurfaceAlpha;
      style.backdrop_blur_sigma = kRaisedBackdropBlurSigma;
      break;
    case SurfaceLayer::kOverlay:
      style.corner_radius = kOverlayCornerRadius;
      style.surface_alpha = kOverlaySurfaceAlpha;
      style.backdrop_blur_sigma = kOverlayBackdropBlurSigma;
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

  // KibaOS surfaces are opaque: never install a backdrop blur.
  layer->SetBackgroundBlur(0.0f);
}

}  // namespace aura::kibaos
