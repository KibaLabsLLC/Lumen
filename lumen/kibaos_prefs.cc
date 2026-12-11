// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/kibaos_prefs.h"

#include <memory>
#include <utility>

#include "ash/public/cpp/ash_prefs.h"
#include "base/memory/scoped_refptr.h"
#include "chromeos/ash/components/audio/audio_devices_pref_handler_impl.h"
#include "components/prefs/in_memory_pref_store.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/pref_service_factory.h"

namespace kibaos {

std::unique_ptr<PrefService> CreateLocalState() {
  auto registry = base::MakeRefCounted<PrefRegistrySimple>();
  ash::RegisterLocalStatePrefs(registry.get());
  // ash::RegisterLocalStatePrefs() does not cover the audio device prefs;
  // Chrome registers them from its browser prefs, and the shell now owns the
  // handler that reads them.
  ash::AudioDevicesPrefHandlerImpl::RegisterPrefs(registry.get());

  PrefServiceFactory factory;
  factory.set_user_prefs(base::MakeRefCounted<InMemoryPrefStore>());
  // No asynchronous preference load: the shell needs its local state fully
  // populated before ash::Shell::CreateInstance() runs.
  factory.set_async(false);
  return factory.Create(registry);
}

}  // namespace kibaos
