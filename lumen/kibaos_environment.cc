// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/kibaos_environment.h"

#include <optional>
#include <string>

#include "base/environment.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "build/chromeos_buildflags.h"
#include "components/version_info/channel.h"

namespace kibaos {
namespace {

constexpr char kVersionString[] = "KibaOS 1.0.0";

constexpr char kChannelEnvVar[] = "KIBAOS_CHANNEL";
constexpr char kLoggingRedirectDisabledEnvVar[] =
    "KIBAOS_LOGGING_REDIRECT_DISABLED";

}  // namespace

std::string GetVersionString() {
  return kVersionString;
}

version_info::Channel GetChannel() {
  auto env = base::Environment::Create();
  if (!env) {
    return version_info::Channel::UNKNOWN;
  }
  // GetVar returns nullopt when the variable is unset. A variable that is set
  // to the empty string is not a channel, so it falls through to UNKNOWN.
  const std::optional<std::string> channel_str = env->GetVar(kChannelEnvVar);
  if (!channel_str.has_value()) {
    return version_info::Channel::UNKNOWN;
  }

  // Accept any letter case and surrounding spaces so a value like "Stable "
  // still selects the channel instead of silently falling back to UNKNOWN.
  const std::string channel = base::ToLowerASCII(
      base::TrimWhitespaceASCII(*channel_str, base::TRIM_ALL));
  if (channel == "stable") return version_info::Channel::STABLE;
  if (channel == "beta")   return version_info::Channel::BETA;
  if (channel == "dev")    return version_info::Channel::DEV;
  if (channel == "canary") return version_info::Channel::CANARY;
  return version_info::Channel::UNKNOWN;
}

void SetUpLockedFullscreenEnvironment() {
  // In a full KibaOS session: disable VT switching, blank other TTYs,
  // suppress D-Bus notifications to the lock screen, etc.
  // These operations require root or CAP_SYS_TTY_CONFIG; in Lumen's
  // non-root development mode this is intentionally a no-op.
}

bool IsLoggingRedirectDisabled() {
  auto env = base::Environment::Create();
  if (!env) {
    return false;
  }
  return env->GetVar(kLoggingRedirectDisabledEnvVar)
             .value_or(std::string()) == "1";
}

}  // namespace kibaos
