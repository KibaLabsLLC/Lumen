// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ui/aura/kibaos_window_effects.h"

#include <algorithm>

#include "base/check.h"
#include "ui/aura/window.h"
#include "ui/compositor/layer.h"
#include "ui/gfx/geometry/rounded_corners_f.h"

namespace aura::kibaos {

namespace {

// At or above this alpha a KibaOS surface is fully opaque, so it does not pay
// for a backdrop blur nobody can see.
constexpr float kOpaqueSurfaceAlpha = 0.995f;

// Per-layer surface metrics. The alpha decides how much of the desktop shows
// through a sheet and the blur how much of its detail: the layer a surface
// belongs to is what makes a stack of sheets read as depth rather than as
// several unrelated panels.
constexpr float kBaseSurfaceAlpha = 0.78f;
constexpr float kRaisedSurfaceAlpha = 0.72f;
constexpr float kOverlaySurfaceAlpha = 0.62f;

constexpr float kBaseBackdropBlurSigma = 12.0f;
constexpr float kRaisedBackdropBlurSigma = 18.0f;
constexpr float kOverlayBackdropBlurSigma = 24.0f;

// Cards and navigation controls sit inside a base surface, so they take the
// card radius; dialogs and quick settings panels take the 28 px mockup radius.
constexpr float kRaisedCornerRadius = 20.0f;
constexpr float kOverlayCornerRadius = 28.0f;

// The compositor rejects blur qualities outside of this range.
constexpr float kMinBackdropBlurQuality = 0.1f;
constexpr float kMaxBackdropBlurQuality = 1.0f;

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
  CHECK(window);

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

  if (translucent && style.backdrop_blur_sigma > 0.0f) {
    layer->SetBackgroundBlur(style.backdrop_blur_sigma);
    layer->SetBackdropFilterQuality(std::clamp(
        style.backdrop_blur_quality, kMinBackdropBlurQuality,
        kMaxBackdropBlurQuality));
  } else {
    layer->SetBackgroundBlur(0.0f);
  }
}

}  // namespace aura::kibaos
