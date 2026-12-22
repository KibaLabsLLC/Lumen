// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_LUMEN_SETTINGS_WINDOW_H_
#define LUMEN_LUMEN_SETTINGS_WINDOW_H_

// LDE's native Settings window.
//
// The window is built with Views only. It has no WebUI page and no browser
// process. Each control is wired to the platform object that owns the setting:
// DarkLightModeControllerImpl (appearance), MessageCenter (Do Not Disturb),
// NetworkStateHandler and TechnologyStateController (Wi-Fi),
// CrasAudioHandler (output volume and mute), NightLightControllerImpl and
// DisplayManager (displays and Night Light).

namespace kibaos {

// Shows the LDE Settings window. A second call raises the existing window
// instead of creating another one. Must be called on the UI thread after
// ash::Shell has been created.
void ShowLumenSettingsWindow();

// Closes and destroys the LDE Settings window, if it is open. Call this before
// ash::Shell is destroyed so the window stops observing shell-owned objects.
void CloseLumenSettingsWindow();

}  // namespace kibaos

#endif  // LUMEN_LUMEN_SETTINGS_WINDOW_H_
