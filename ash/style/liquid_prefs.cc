// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/style/liquid_prefs.h"

#include <algorithm>

#include "ash/constants/ash_features.h"
#include "ash/constants/ash_pref_names.h"
#include "ash/shell.h"
#include "ash/style/kibaos_theme.h"
#include "base/feature_list.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"

namespace ash::liquid {

namespace {

// The defaults of both prefs. They are the values the KibaOS layers already
// paint, so a profile that never touched the prefs looks exactly as before.
constexpr int kNoTintSeed = -1;
constexpr double kNoGlassAlpha = 0.0;

int AlphaByte(float alpha) {
  return static_cast<int>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f + 0.5f);
}

}  // namespace

void RegisterLiquidShellPrefs(PrefRegistrySimple* registry) {
  registry->RegisterIntegerPref(prefs::kLiquidShellTintSeed, kNoTintSeed);
  registry->RegisterDoublePref(prefs::kLiquidShellGlassAlpha, kNoGlassAlpha);
}

GlassSettings GetGlassSettingsFromPrefs(const PrefService* prefs) {
  GlassSettings settings;
  if (!prefs) {
    return settings;
  }

  // The tint seed is an index into the KibaOS accent palette
  // (kibaos::AccentColors()), so the tint is always a color of the design and
  // never a value of its own.
  if (prefs->FindPreference(prefs::kLiquidShellTintSeed)) {
    const int seed = prefs->GetInteger(prefs::kLiquidShellTintSeed);
    if (seed >= 0) {
      settings.tinted = true;
      settings.tint = kibaos::GetAccentColor(static_cast<size_t>(seed));
    }
  }

  if (prefs->FindPreference(prefs::kLiquidShellGlassAlpha)) {
    const double alpha = prefs->GetDouble(prefs::kLiquidShellGlassAlpha);
    if (alpha > 0.0) {
      settings.alpha =
          std::clamp(static_cast<float>(alpha), kMinGlassAlpha, 1.0f);
    }
  }

  return settings;
}

GlassSettings GetGlassSettings() {
  if (!base::FeatureList::IsEnabled(features::kLiquidShell) ||
      !Shell::HasInstance()) {
    return GlassSettings();
  }
  return GetGlassSettingsFromPrefs(Shell::Get()->local_state());
}

SkColor ApplyGlassSettings(SkColor color, const GlassSettings& settings) {
  SkColor out = settings.tinted ? SkColorSetA(settings.tint, SkColorGetA(color))
                                : color;
  if (settings.alpha) {
    out = SkColorSetA(out, AlphaByte(*settings.alpha));
  }
  return out;
}

}  // namespace ash::liquid
