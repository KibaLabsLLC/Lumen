// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_KIBAOS_PREFS_H_
#define LUMEN_KIBAOS_PREFS_H_

#include <memory>

class PrefService;

namespace kibaos {

// Creates the shell's local-state PrefService, the equivalent of Chrome's
// g_browser_process->local_state().
//
// Ash registers and reads local-state prefs throughout shell start-up
// (wallpaper, night light, power, display, input device settings, ...), so this
// must exist before ash::Shell::CreateInstance(). Chrome used to own this
// object in the browser process; Lumen now owns it directly.
//
// Prefs are currently kept in memory. Persisting them under the KibaOS user
// data directory is a separate change.
std::unique_ptr<PrefService> CreateLocalState();
std::unique_ptr<PrefService> CreateSigninPrefs();
std::unique_ptr<PrefService> CreateUserPrefs();

}  // namespace kibaos

#endif  // LUMEN_KIBAOS_PREFS_H_
