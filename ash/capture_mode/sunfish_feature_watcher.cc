// Copyright 2025 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/capture_mode/sunfish_feature_watcher.h"

#include "ash/public/cpp/capture_mode/capture_mode_api.h"
#include "ash/session/session_controller_impl.h"
#include "ash/shell.h"
#include "base/functional/bind.h"
#include "ui/aura/window.h"

namespace ash {
namespace {

// Mirrors `lens::prefs::kLensOverlaySettings`. Kept local so Ash does not
// depend on //components/lens.
constexpr char kLensOverlaySettingsPref[] = "lens.policy.lens_overlay_settings";

}  // namespace

SunfishFeatureWatcher::SunfishFeatureWatcher(
    SessionControllerImpl& session_controller,
    Shell& shell)
    : can_show_sunfish_ui_(::ash::CanShowSunfishUi()) {
  session_controller_observation_.Observe(&session_controller);
  shell_observation_.Observe(&shell);
  OnActiveUserPrefServiceChanged(session_controller.GetActivePrefService());
}

SunfishFeatureWatcher::~SunfishFeatureWatcher() = default;

void SunfishFeatureWatcher::AddObserver(Observer* observer) {
  observers_.AddObserver(observer);
}

void SunfishFeatureWatcher::RemoveObserver(Observer* observer) {
  observers_.RemoveObserver(observer);
}

void SunfishFeatureWatcher::UpdateFeatureStates() {
  bool new_sunfish_state = ::ash::CanShowSunfishUi();

  if (new_sunfish_state == can_show_sunfish_ui_) {
    return;
  }

  can_show_sunfish_ui_ = new_sunfish_state;

  for (Observer& observer : observers_) {
    observer.OnSunfishFeatureStatesChanged(*this);
  }
}

void SunfishFeatureWatcher::OnActiveUserPrefServiceChanged(
    PrefService* pref_service) {
  if (pref_change_registrar_.prefs() == pref_service) {
    return;
  }

  UpdateFeatureStates();

  pref_change_registrar_.Reset();
  if (pref_service == nullptr) {
    // Do not add observers on a null pref service.
    return;
  }
  pref_change_registrar_.Init(pref_service);

  base::RepeatingClosure update_feature_states =
      base::BindRepeating(&SunfishFeatureWatcher::UpdateFeatureStates,
                          weak_ptr_factory_.GetWeakPtr());

  pref_change_registrar_.Add(kLensOverlaySettingsPref, update_feature_states);
}

void SunfishFeatureWatcher::OnPinnedStateChanged(aura::Window* pinned_window) {
  UpdateFeatureStates();
}

}  // namespace ash
