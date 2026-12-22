// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_SYSTEM_KIBAOS_KIBA_APP_LAUNCHER_H_
#define ASH_SYSTEM_KIBAOS_KIBA_APP_LAUNCHER_H_

#include "ash/ash_export.h"
#include "base/functional/callback.h"

namespace ash::kibaos {

// The desktop apps the KibaOS dock and Quick Settings actions open.
enum class KibaApp {
  kFiles,
  kFirefox,
  kDiscord,
  kTerminal,
  kSpotify,
  kSteam,
  kSettings,
  kTrash,
};

// Starts |app| as an external desktop process on the current session.
// Tries the KibaOS wrapper and the common Linux app commands in order and
// launches the first installed one. Returns true after the command starts;
// false when the app is not installed or the launch fails.
ASH_EXPORT bool OpenKibaApp(KibaApp app);

// The embedder installs its own Settings handler (Lumen's native Settings
// window). It runs before the external Settings app candidates; returning false
// falls back to those candidates. Reset it before the embedder shuts down.
using KibaSettingsLauncher = base::RepeatingCallback<bool()>;
ASH_EXPORT void SetKibaSettingsLauncher(KibaSettingsLauncher launcher);

}  // namespace ash::kibaos

#endif  // ASH_SYSTEM_KIBAOS_KIBA_APP_LAUNCHER_H_
