// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/lumen_login_screen_client.h"

#include <utility>

#include "ash/login/ui/lock_screen.h"
#include "ash/public/cpp/child_accounts/parent_access_controller.h"
#include "ash/public/cpp/session/session_types.h"
#include "ash/session/session_controller_impl.h"
#include "ash/shell.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "base/location.h"
#include "base/task/sequenced_task_runner.h"
#include "components/session_manager/session_manager_types.h"

namespace kibaos {

LumenLoginScreenClient::LumenLoginScreenClient() = default;

LumenLoginScreenClient::~LumenLoginScreenClient() = default;

void LumenLoginScreenClient::AuthenticateUserWithPasswordOrPin(
    const AccountId& account_id,
    const std::string& password,
    bool authenticated_by_pin,
    base::OnceCallback<void(bool)> callback) {
  const bool at_lock_screen =
      ash::LockScreen::HasInstance() &&
      ash::LockScreen::Get()->screen_type() ==
          ash::LockScreen::ScreenType::kLock;
  if (at_lock_screen) {
    // This desktop has no password, so any entry on the lock screen unlocks.
    // Report the result first and unlock on the next task, so the lock screen
    // widget is not destroyed inside the password field's own callback.
    std::move(callback).Run(/*success=*/true);
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE,
        base::BindOnce(&LumenLoginScreenClient::UnlockAfterLockScreen,
                       weak_factory_.GetWeakPtr()));
    return;
  }
  // There is no account sign-in on this desktop. The login screen is not
  // shown, so decline instead of leaving the attempt pending.
  std::move(callback).Run(/*success=*/false);
}

void LumenLoginScreenClient::UnlockAfterLockScreen() {
  if (!ash::Shell::HasInstance()) {
    return;
  }
  ash::SessionControllerImpl* controller =
      ash::Shell::Get()->session_controller();
  if (!controller || controller->GetSessionState() !=
                         session_manager::SessionState::LOCKED) {
    return;
  }
  ash::SessionInfo info;
  info.can_lock_screen = true;
  info.should_lock_screen_automatically = false;
  info.state = session_manager::SessionState::ACTIVE;
  controller->SetSessionInfo(info);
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
