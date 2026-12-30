// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_SYSTEM_KIBAOS_KIBA_ICON_THEME_H_
#define ASH_SYSTEM_KIBAOS_KIBA_ICON_THEME_H_

#include <string>
#include <string_view>

#include "ash/ash_export.h"
#include "ui/gfx/image/image_skia.h"

namespace ash::kibaos {

// The icon pack used when neither the user nor the session selects one:
// https://github.com/vinceliuice/Colloid-icon-theme
ASH_EXPORT inline constexpr char kDefaultIconThemeName[] = "Colloid";

// The icon theme the shell resolves themed icons from. Returns
// $KIBAOS_ICON_THEME when it is set and not empty, otherwise
// kDefaultIconThemeName ("Colloid").
ASH_EXPORT std::string GetKibaIconThemeName();

// Returns the icon for |icon_name| from the installed icon packs, following
// the freedesktop Icon Theme specification:
//   1. the selected theme ("Colloid" by default),
//   2. its Inherits= themes (recursively),
//   3. hicolor, Adwaita and breeze,
//   4. the bundled Colloid default pack compiled into the shell.
// The first readable PNG file wins. SVG-only installed themes are skipped
// because the shell has no SVG decoder, so those icons use the bundled Colloid
// default pack instead. Returns a null image when no icon exists; callers then
// draw their own default glyph.
ASH_EXPORT gfx::ImageSkia GetKibaThemedIcon(std::string_view icon_name);

// Drops the decoded-icon and theme-index caches. The next lookup reads the
// icon themes from disk again.
ASH_EXPORT void ClearKibaIconCache();

}  // namespace ash::kibaos

#endif  // ASH_SYSTEM_KIBAOS_KIBA_ICON_THEME_H_
