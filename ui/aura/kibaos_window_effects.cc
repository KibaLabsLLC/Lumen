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

// Per-layer surface metrics. KibaOS surfaces are solid opaque sheets again:
// every layer uses a full alpha and no backdrop blur. The layer a surface
// belongs to only sets its corner radius. Translucent or blurred layers made
// the whole LDE shell surface render black on the software GL path, so the
// glass look stays off until that compositor path is fixed.
constexpr float kBaseSurfaceAlpha = 1.0f;
constexpr float kRaisedSurfaceAlpha = 1.0f;
constexpr float kOverlaySurfaceAlpha = 1.0f;

constexpr float kBaseBackdropBlurSigma = 0.0f;
constexpr float kRaisedBackdropBlurSigma = 0.0f;
constexpr float kOverlayBackdropBlurSigma = 0.0f;

// Kept for callers that still set the field. No layer turns a backdrop blur
// on, so the compositor never takes the blurred-backdrop path.
constexpr float kBackdropBlurQuality = 0.33f;

// Cards and navigation controls sit inside a base surface, so they take the
// card radius; dialogs and quick settings panels take the 28 px panel radius.
constexpr float kRaisedCornerRadius = 20.0f;
constexpr float kOverlayCornerRadius = 28.0f;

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
  // `SetTransparent()` keeps the layer in sync with `Window::transparent()`.
  // Solid surfaces must be opaque: a translucent window layer is one of the
  // paths that blackens the shell frame on the LDE software GL compositor.
  window->SetTransparent(translucent);

  // The surface model is solid: always clear any backdrop blur a widget may
  // have installed earlier, so a reused window cannot keep a glass look.
  layer->SetBackgroundBlur(0.0f);
  if (translucent && style.backdrop_blur_sigma > 0.0f) {
    layer->SetBackgroundBlur(style.backdrop_blur_sigma);
    layer->SetBackdropFilterQuality(style.backdrop_blur_quality);
  }
}

}  // namespace aura::kibaos
