// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_STYLE_LIQUID_PREFS_H_
#define ASH_STYLE_LIQUID_PREFS_H_

#include <optional>

#include "third_party/skia/include/core/SkColor.h"

class PrefRegistrySimple;
class PrefService;

namespace ash::liquid {

// The smallest glass alpha the prefs accept. Below it a glass sheet stops being
// a surface and the text on it loses its contrast.
inline constexpr float kMinGlassAlpha = 0.05f;

// How the Liquid Shell paints glass, taken from the user's prefs.
struct GlassSettings {
  // True when the user picked a tint seed: the glass then takes that hue and
  // keeps the alpha of the KibaOS layer it belongs to.
  bool tinted = false;
  SkColor tint = SK_ColorTRANSPARENT;
  // An alpha override in [kMinGlassAlpha, 1]. Empty keeps the alpha that the
  // KibaOS layer defines in ui/aura/kibaos_window_effects.h.
  std::optional<float> alpha;
};

// Registers the Liquid Shell local-state prefs. They are registered with the
// rest of Ash so that a stored value survives a session; their values are read
// only when kLiquidShell is on, so registering them changes no behaviour.
void RegisterLiquidShellPrefs(PrefRegistrySimple* registry);

// The settings to paint with now. Returns the defaults when kLiquidShell is off
// or when the shell has no local state yet.
GlassSettings GetGlassSettings();

// The settings stored in `prefs`. A missing pref reads as its default, which is
// "no tint" and "no alpha override".
GlassSettings GetGlassSettingsFromPrefs(const PrefService* prefs);

// Applies `settings` to `color`: a tint seed replaces the hue, an alpha pref
// replaces the alpha, and each keeps the other value.
SkColor ApplyGlassSettings(SkColor color, const GlassSettings& settings);

}  // namespace ash::liquid

#endif  // ASH_STYLE_LIQUID_PREFS_H_
