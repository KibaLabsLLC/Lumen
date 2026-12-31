// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/lumen_login_screen_client.h"

#include <utility>

#include "ash/public/cpp/child_accounts/parent_access_controller.h"
#include "base/functional/callback.h"

namespace kibaos {

LumenLoginScreenClient::LumenLoginScreenClient() = default;

LumenLoginScreenClient::~LumenLoginScreenClient() = default;

void LumenLoginScreenClient::AuthenticateUserWithPasswordOrPin(
    const AccountId& account_id,
    const std::string& password,
    bool authenticated_by_pin,
    base::OnceCallback<void(bool)> callback) {
  // There is no account sign-in on this desktop. Decline the attempt so the
  // caller is never left waiting.
  std::move(callback).Run(/*success=*/false);
}

void LumenLoginScreenClient::AuthenticateUserWithEasyUnlock(
    const AccountId& account_id) {}

void LumenLoginScreenClient::AuthenticateUserWithChallengeResponse(
    const AccountId& account_id,
    base::OnceCallback<void(bool)> callback) {
  std::move(callback).Run(/*success=*/false);
}

ash::ParentCodeValidationResult
LumenLoginScreenClient::ValidateParentAccessCode(
    const AccountId& account_id,
    const std::string& access_code,
    base::Time validation_time) {
  return ash::ParentCodeValidationResult::kInternalError;
}

void LumenLoginScreenClient::OnFocusPod(const AccountId& account_id) {}

void LumenLoginScreenClient::CancelAddUser() {}

void LumenLoginScreenClient::ShowGuestTosScreen() {}

void LumenLoginScreenClient::OnMaxIncorrectPasswordAttempted(
    const AccountId& account_id) {}

void LumenLoginScreenClient::FocusOobeDialog() {}

void LumenLoginScreenClient::ShowGaiaSignin(
    const AccountId& prefilled_account) {}

void LumenLoginScreenClient::StartUserRecovery(
    const AccountId& account_to_recover) {}

void LumenLoginScreenClient::ShowOsInstallScreen() {}

void LumenLoginScreenClient::OnRemoveUserWarningShown() {}

void LumenLoginScreenClient::RemoveUser(const AccountId& account_id) {}

void LumenLoginScreenClient::LaunchPublicSession(
    const AccountId& account_id,
    const std::string& locale,
    const std::string& input_method) {}

void LumenLoginScreenClient::RequestPublicSessionKeyboardLayouts(
    const AccountId& account_id,
    const std::string& locale) {}

void LumenLoginScreenClient::HandleAccelerator(
    ash::LoginAcceleratorAction action) {}

void LumenLoginScreenClient::ShowAccountAccessHelpApp(
    gfx::NativeWindow parent_window) {}

void LumenLoginScreenClient::ShowParentAccessHelpApp() {}

void LumenLoginScreenClient::OnFocusLeavingSystemTray(bool reverse) {}

void LumenLoginScreenClient::OnSystemTrayBubbleShown() {}

void LumenLoginScreenClient::OnLoginScreenShown() {}

views::Widget* LumenLoginScreenClient::GetLoginWindowWidget() {
  return nullptr;
}

}  // namespace kibaos
