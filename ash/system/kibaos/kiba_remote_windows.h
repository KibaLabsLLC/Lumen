// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_SYSTEM_KIBAOS_KIBA_REMOTE_WINDOWS_H_
#define ASH_SYSTEM_KIBAOS_KIBA_REMOTE_WINDOWS_H_

#include <stdint.h>

#include <string>
#include <vector>

#include "ash/ash_export.h"
#include "base/functional/callback.h"

namespace ash::kibaos {

// A window the embedder's compositor manages outside Ash's own window list.
// In --lde-drm mode LDE composes external Wayland client windows itself, so
// the dock learns about them through this list. The dock matches |app_id| and
// |title| the same way it matches Aura windows.
struct KibaRemoteWindow {
  uint32_t id = 0;
  std::string app_id;
  std::string title;
  // True when this window holds the keyboard focus.
  bool active = false;
  // Minimized windows stay listed so the dock keeps their running dot and can
  // restore them on a click.
  bool minimized = false;
  // Higher values stack above lower values. Lists arrive topmost first.
  uint64_t stack_order = 0;
};

// Receives the current remote window list whenever the dock subscribes and
// after every change. Runs on the UI thread.
class ASH_EXPORT KibaRemoteWindowsObserver {
 public:
  virtual void OnRemoteWindowsChanged(
      const std::vector<KibaRemoteWindow>& windows) = 0;

 protected:
  KibaRemoteWindowsObserver() = default;
  virtual ~KibaRemoteWindowsObserver() = default;
};

// Adds or removes an observer. A new observer immediately receives the current
// list, which may be empty when the embedder has no remote windows.
ASH_EXPORT void AddKibaRemoteWindowsObserver(
    KibaRemoteWindowsObserver* observer);
ASH_EXPORT void RemoveKibaRemoteWindowsObserver(
    KibaRemoteWindowsObserver* observer);

// Replaces the current remote window list and notifies every observer. The
// embedder calls this on the UI thread.
ASH_EXPORT void SetKibaRemoteWindows(
    std::vector<KibaRemoteWindow> windows);

// The embedder installs the action that focuses (|minimize| false) or minimizes
// (|minimize| true) the remote window with |id|. Reset it before the embedder
// shuts down.
using KibaRemoteWindowCommand =
    base::RepeatingCallback<void(uint32_t id, bool minimize)>;
ASH_EXPORT void SetKibaRemoteWindowCommand(KibaRemoteWindowCommand command);

// Runs the installed action for |id|. Returns false when no embedder action is
// installed.
ASH_EXPORT bool RunKibaRemoteWindowCommand(uint32_t id, bool minimize);

}  // namespace ash::kibaos

#endif  // ASH_SYSTEM_KIBAOS_KIBA_REMOTE_WINDOWS_H_
