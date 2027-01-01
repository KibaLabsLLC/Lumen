// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef UI_AURA_KIBAOS_WINDOW_EFFECTS_H_
#define UI_AURA_KIBAOS_WINDOW_EFFECTS_H_

#include "ui/aura/aura_export.h"

namespace aura {

class Window;

namespace kibaos {

// The radius of a KibaOS window corner, in DIP.
inline constexpr float kWindowCornerRadius = 24.0f;

// The KibaOS window surface model.
//
// KibaOS surfaces are frosted liquid glass sheets: the compositor rounds the
// window's layer and blurs what is behind it, and the UI paints a translucent
// tint, a bright top sheen and a glass rim. The layer a surface belongs to
// decides its radius and how much of the backdrop shows through, so one plane
// on the desktop and one dialog on top of it read as one material. This is the
// compositor-level counterpart of ash::kibaos (ash/style/kibaos_theme.h), which
// owns the colors.
struct SurfaceStyle {
  // The radius applied to all four corners of the window layer, in DIP.
  float corner_radius = kWindowCornerRadius;
  // Backdrop blur radius, in DIP. Zero turns the blur off.
  float backdrop_blur_sigma = 26.0f;
  // Fraction of the full blur resolution used for the backdrop.
  float backdrop_blur_quality = 0.33f;
  // Opacity of the surface tint, from 0 (clear) to 1 (opaque).
  float surface_alpha = 0.72f;
};

// The layers of the KibaOS surface stack. Every layer is an opaque sheet; a
// surface on a higher layer sits above the ones below it.
enum class SurfaceLayer {
  // Window frames, the taskbar and other surfaces that meet the desktop.
  kBase,
  // Cards, menus and the shelf navigation controls: surfaces that sit on a base
  // surface rather than on the desktop itself.
  kRaised,
  // Dialogs, trays and transient sheets over everything else.
  kOverlay,
};

// The KibaOS style for `layer`: corner radius, frosted tint alpha and backdrop
// blur radius.
AURA_EXPORT SurfaceStyle SurfaceStyleForLayer(SurfaceLayer layer);

// Applies the KibaOS surface model to `window`'s compositor layer: the layer
// is rounded to `style.corner_radius`, made transparent when the tint is not
// opaque, and given the backdrop blur from `style`.
//
// The Ash system dialogs call this for their window (see
// ash/style/system_dialog_delegate_view.cc), so dialogs are rounded opaque
// panels. A null `window` is ignored.
AURA_EXPORT void ApplySurfaceStyle(Window* window, const SurfaceStyle& style);

}  // namespace kibaos
}  // namespace aura

#endif  // UI_AURA_KIBAOS_WINDOW_EFFECTS_H_
