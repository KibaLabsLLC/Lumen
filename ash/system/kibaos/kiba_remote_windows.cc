// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/system/kibaos/kiba_remote_windows.h"

#include <utility>

#include "base/no_destructor.h"
#include "base/observer_list.h"

namespace ash::kibaos {

namespace {

std::vector<KibaRemoteWindow>& RemoteWindows() {
  static base::NoDestructor<std::vector<KibaRemoteWindow>> windows;
  return *windows;
}

base::ObserverList<KibaRemoteWindowsObserver>::Unchecked& Observers() {
  static base::NoDestructor<
      base::ObserverList<KibaRemoteWindowsObserver>::Unchecked>
      observers;
  return *observers;
}

KibaRemoteWindowCommand& Command() {
  static base::NoDestructor<KibaRemoteWindowCommand> command;
  return *command;
}

}  // namespace

void AddKibaRemoteWindowsObserver(KibaRemoteWindowsObserver* observer) {
  if (!observer || Observers().HasObserver(observer)) {
    return;
  }
  Observers().AddObserver(observer);
  observer->OnRemoteWindowsChanged(RemoteWindows());
}

void RemoveKibaRemoteWindowsObserver(KibaRemoteWindowsObserver* observer) {
  if (!observer) {
    return;
  }
  Observers().RemoveObserver(observer);
}

void SetKibaRemoteWindows(std::vector<KibaRemoteWindow> windows) {
  // Copy the list into the observers' view of it before notifying, so an
  // observer that changes the list from its callback cannot invalidate the
  // snapshot another observer is reading.
  RemoteWindows() = std::move(windows);
  const std::vector<KibaRemoteWindow> snapshot = RemoteWindows();
  for (KibaRemoteWindowsObserver& observer : Observers()) {
    observer.OnRemoteWindowsChanged(snapshot);
  }
}

void SetKibaRemoteWindowCommand(KibaRemoteWindowCommand command) {
  Command() = std::move(command);
}

bool RunKibaRemoteWindowCommand(uint32_t id, bool minimize) {
  // Copy first: the command callback may reset the installed command while it
  // runs (for example on shutdown), which would overwrite the object mid-run.
  const KibaRemoteWindowCommand command = Command();
  if (command.is_null()) {
    return false;
  }
  command.Run(id, minimize);
  return true;
}

}  // namespace ash::kibaos
