// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/kibaos_prefs.h"

#include <memory>
#include <utility>

#include "ash/constants/ash_pref_names.h"
#include "ash/public/cpp/ash_prefs.h"
#include "base/memory/scoped_refptr.h"
#include "chromeos/ash/components/audio/audio_devices_pref_handler_impl.h"
#include "chromeos/ash/services/bluetooth_config/bluetooth_power_controller_impl.h"
#include "chromeos/ash/services/bluetooth_config/device_name_manager_impl.h"
#include "components/live_caption/pref_names.h"
#include "components/prefs/in_memory_pref_store.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/pref_service_factory.h"
#include "components/user_manager/known_user.h"

namespace kibaos {
namespace {

std::unique_ptr<PrefService> CreatePrefService(
    scoped_refptr<PrefRegistrySimple> registry) {
  PrefServiceFactory factory;
  factory.set_user_prefs(base::MakeRefCounted<InMemoryPrefStore>());
  factory.set_async(false);
  return factory.Create(registry);
}

void RegisterLdeProfilePrefs(PrefRegistrySimple* registry) {
  registry->RegisterBooleanPref(::prefs::kLiveCaptionEnabled, false);
  registry->RegisterIntegerPref(ash::prefs::kAltEventRemappedToRightClick, 0);
  registry->RegisterIntegerPref(ash::prefs::kSearchEventRemappedToRightClick,
                                0);
  registry->RegisterIntegerPref(
      ash::prefs::kKeyEventRemappedToSixPackDelete, 0);
  registry->RegisterIntegerPref(ash::prefs::kKeyEventRemappedToSixPackEnd, 0);
  registry->RegisterIntegerPref(ash::prefs::kKeyEventRemappedToSixPackHome, 0);
  registry->RegisterIntegerPref(
      ash::prefs::kKeyEventRemappedToSixPackPageUp, 0);
  registry->RegisterIntegerPref(
      ash::prefs::kKeyEventRemappedToSixPackPageDown, 0);
}

}  // namespace

std::unique_ptr<PrefService> CreateLocalState() {
  auto registry = base::MakeRefCounted<PrefRegistrySimple>();
  ash::RegisterLocalStatePrefs(registry.get());
  user_manager::KnownUser::RegisterPrefs(registry.get());
  // ash::RegisterLocalStatePrefs() does not cover the audio device prefs;
  // Chrome registers them from its browser prefs, and the shell now owns the
  // handler that reads them.
  ash::AudioDevicesPrefHandlerImpl::RegisterPrefs(registry.get());
  // The Bluetooth config service stores the adapter power state and device
  // nicknames in local state. Chrome registered these in its browser process;
  // Lumen owns local state now and Bluetooth toggles need them registered.
  ash::bluetooth_config::BluetoothPowerControllerImpl::RegisterLocalStatePrefs(
      registry.get());
  ash::bluetooth_config::DeviceNameManagerImpl::RegisterLocalStatePrefs(
      registry.get());

  return CreatePrefService(registry);
}

std::unique_ptr<PrefService> CreateSigninPrefs() {
  auto registry = base::MakeRefCounted<PrefRegistrySimple>();
  ash::RegisterSigninProfilePrefs(registry.get(), /*country=*/"",
                                  /*for_test=*/false);
  RegisterLdeProfilePrefs(registry.get());
  return CreatePrefService(registry);
}

std::unique_ptr<PrefService> CreateUserPrefs() {
  auto registry = base::MakeRefCounted<PrefRegistrySimple>();
  ash::RegisterUserProfilePrefs(registry.get(), /*country=*/"",
                                /*for_test=*/false);
  RegisterLdeProfilePrefs(registry.get());
  return CreatePrefService(registry);
}

}  // namespace kibaos
