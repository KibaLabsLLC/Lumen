// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_LUMEN_SESSION_CONTROLLER_CLIENT_H_
#define LUMEN_LUMEN_SESSION_CONTROLLER_CLIENT_H_

#include <optional>
#include <tuple>

#include "ash/public/cpp/session/session_controller_client.h"
#include "base/files/file_path.h"
#include "base/memory/raw_ptr.h"
#include "components/account_id/account_id.h"

class PrefService;

namespace ash {
class SessionControllerImpl;
}

namespace kibaos {

class LumenSessionControllerClient final : public ash::SessionControllerClient {
 public:
  LumenSessionControllerClient(ash::SessionControllerImpl* controller,
                               PrefService* signin_prefs,
                               PrefService* user_prefs);
  ~LumenSessionControllerClient() override;

  LumenSessionControllerClient(const LumenSessionControllerClient&) = delete;
  LumenSessionControllerClient& operator=(
      const LumenSessionControllerClient&) = delete;

  void Initialize();

  // Shows the Ash lock screen and marks the session as locked. The lock screen
  // itself is created here because LDE has no browser process to do it.
  void RequestLockScreen() override;
  void RequestSignOut() override;
  void RequestRestartForUpdate() override;
  void AttemptRestartChrome() override;
  void SwitchActiveUser(const AccountId& account_id) override;
  void CycleActiveUser(ash::CycleUserDirection direction) override;
  void ShowMultiProfileLogin() override;
  PrefService* GetSigninScreenPrefService() override;
  PrefService* GetUserPrefService(const AccountId& account_id) override;
  base::FilePath GetProfilePath(const AccountId& account_id) override;
  std::tuple<bool, bool> IsEligibleForSeaPen(
      const AccountId& account_id) override;
  std::optional<int> GetExistingUsersCount() const override;

 private:
  raw_ptr<ash::SessionControllerImpl> controller_;
  raw_ptr<PrefService> signin_prefs_;
  raw_ptr<PrefService> user_prefs_;
  AccountId account_id_;
  bool initialized_ = false;
};

}  // namespace kibaos

#endif  // LUMEN_LUMEN_SESSION_CONTROLLER_CLIENT_H_
