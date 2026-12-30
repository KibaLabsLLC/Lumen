// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_SYSTEM_KIBAOS_KIBA_APP_LAUNCHER_H_
#define ASH_SYSTEM_KIBAOS_KIBA_APP_LAUNCHER_H_

#include <string>
#include <vector>

#include "ash/ash_export.h"
#include "base/functional/callback.h"
#include "ui/gfx/image/image_skia.h"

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

// An installed XDG desktop application found on the session's application
// directories.
struct DesktopApp {
  // The desktop-file id, for example "firefox.desktop".
  std::string id;
  // The Name= value shown to the user.
  std::string name;
  // The absolute path of the .desktop file.
  std::string desktop_file;
  // The Icon= value. Empty when the entry names no icon.
  std::string icon_name;
  // The decoded and scaled icon. Null when no PNG icon was found.
  gfx::ImageSkia icon;
};

using DesktopAppsCallback =
    base::OnceCallback<void(std::vector<DesktopApp>)>;

// Scans the XDG application directories for installed .desktop entries and
// decodes their PNG icons on a worker thread. |callback| runs on the calling
// thread with the apps sorted by name. Entries that are not visible
// applications, or whose TryExec is missing, are skipped.
ASH_EXPORT void DiscoverDesktopApps(DesktopAppsCallback callback);

// Launches an installed desktop entry through gio launch, gtk-launch or its
// Exec= command. Returns true after a command starts.
ASH_EXPORT bool LaunchDesktopApp(const DesktopApp& app);

}  // namespace ash::kibaos

#endif  // ASH_SYSTEM_KIBAOS_KIBA_APP_LAUNCHER_H_
