// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_LUMEN_LOGIN_SCREEN_CLIENT_H_
#define LUMEN_LUMEN_LOGIN_SCREEN_CLIENT_H_

#include <string>

#include "ash/public/cpp/login_screen_client.h"
#include "base/time/time.h"
#include "ui/gfx/native_ui_types.h"

namespace kibaos {

// Ash's login and lock screen ask the embedder to authenticate users and show
// sign-in pages. LDE starts directly in an active local session and has no
// browser process, so this client declines authentication and treats every
// sign-in request as a safe no-op.
class LumenLoginScreenClient : public ash::LoginScreenClient {
 public:
  LumenLoginScreenClient();

  LumenLoginScreenClient(const LumenLoginScreenClient&) = delete;
  LumenLoginScreenClient& operator=(const LumenLoginScreenClient&) = delete;

  ~LumenLoginScreenClient() override;

  // ash::LoginScreenClient:
  void AuthenticateUserWithPasswordOrPin(
      const AccountId& account_id,
      const std::string& password,
      bool authenticated_by_pin,
      base::OnceCallback<void(bool)> callback) override;
  void AuthenticateUserWithEasyUnlock(const AccountId& account_id) override;
  void AuthenticateUserWithChallengeResponse(
      const AccountId& account_id,
      base::OnceCallback<void(bool)> callback) override;
  ash::ParentCodeValidationResult ValidateParentAccessCode(
      const AccountId& account_id,
      const std::string& access_code,
      base::Time validation_time) override;
  void OnFocusPod(const AccountId& account_id) override;
  void CancelAddUser() override;
  void ShowGuestTosScreen() override;
  void OnMaxIncorrectPasswordAttempted(const AccountId& account_id) override;
  void FocusOobeDialog() override;
  void ShowGaiaSignin(const AccountId& prefilled_account) override;
  void StartUserRecovery(const AccountId& account_to_recover) override;
  void ShowOsInstallScreen() override;
  void OnRemoveUserWarningShown() override;
  void RemoveUser(const AccountId& account_id) override;
  void LaunchPublicSession(const AccountId& account_id,
                           const std::string& locale,
                           const std::string& input_method) override;
  void RequestPublicSessionKeyboardLayouts(const AccountId& account_id,
                                           const std::string& locale) override;
  void HandleAccelerator(ash::LoginAcceleratorAction action) override;
  void ShowAccountAccessHelpApp(gfx::NativeWindow parent_window) override;
  void ShowParentAccessHelpApp() override;
  void OnFocusLeavingSystemTray(bool reverse) override;
  void OnSystemTrayBubbleShown() override;
  void OnLoginScreenShown() override;
  views::Widget* GetLoginWindowWidget() override;
};

}  // namespace kibaos

#endif  // LUMEN_LUMEN_LOGIN_SCREEN_CLIENT_H_
