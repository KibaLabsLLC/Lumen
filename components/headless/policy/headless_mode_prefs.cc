// Copyright 2023 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/headless/policy/headless_mode_prefs.h"

#include "components/prefs/pref_registry_simple.h"

namespace headless {

namespace prefs {
// Defines availability of the headless mode. A value of 1 means enabled.
const char kHeadlessMode[] = "headless.mode";
}  // namespace prefs

void RegisterPrefs(PrefRegistrySimple* registry) {
  // Headless mode is enabled unless the pref is set to another value.
  registry->RegisterIntegerPref(headless::prefs::kHeadlessMode, 1);
}

}  // namespace headless
