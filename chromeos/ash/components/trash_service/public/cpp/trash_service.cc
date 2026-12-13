// Copyright 2022 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "chromeos/ash/components/trash_service/public/cpp/trash_service.h"

#include <utility>

#include "base/no_destructor.h"
#include "chromeos/ash/components/trash_service/public/mojom/trash_service.mojom.h"

namespace ash::trash_service {

namespace {

LaunchCallback& GetLaunchOverride() {
  static base::NoDestructor<LaunchCallback> callback;
  return *callback;
}

}  // namespace

mojo::PendingRemote<mojom::TrashService> LaunchTrashService() {
  auto& launcher = GetLaunchOverride();
  if (launcher)
    return launcher.Run();

  // There is no service process host without content/.
  return mojo::PendingRemote<mojom::TrashService>();
}

void SetTrashServiceLaunchOverrideForTesting(LaunchCallback callback) {
  GetLaunchOverride() = std::move(callback);
}

}  // namespace ash::trash_service
