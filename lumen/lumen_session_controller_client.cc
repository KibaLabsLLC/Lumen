// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/lumen_session_controller_client.h"

#include <utility>

#include "ash/public/cpp/session/session_types.h"
#include "ash/session/session_controller_impl.h"
#include "base/check.h"
#include "components/session_manager/session_manager_types.h"
#include "components/user_manager/user_type.h"

namespace kibaos {

LumenSessionControllerClient::LumenSessionControllerClient(
    ash::SessionControllerImpl* controller,
    PrefService* signin_prefs,
    PrefService* user_prefs)
    : controller_(controller),
      signin_prefs_(signin_prefs),
      user_prefs_(user_prefs),
      account_id_(AccountId::FromUserEmail("local@kibaos")) {
  CHECK(controller_);
  CHECK(signin_prefs_);
  CHECK(user_prefs_);
}

LumenSessionControllerClient::~LumenSessionControllerClient() {
  if (controller_) {
    controller_->SetClient(nullptr);
  }
}

void LumenSessionControllerClient::Initialize() {
  CHECK(!initialized_);
  initialized_ = true;
  controller_->SetClient(this);

  ash::UserSession session;
  session.session_id = 1;
  session.user_info.account_id = account_id_;
  session.user_info.type = user_manager::UserType::kRegular;
  // The user is shown as "KibaOS" instead of an internal address.
  session.user_info.display_name = "KibaOS";
  session.user_info.display_email = "KibaOS";
  session.user_info.given_name = "KibaOS";
  controller_->UpdateUserSession(session);
  controller_->SetUserSessionOrder({session.session_id});

  ash::SessionInfo info;
  // Locking stays off: LDE has no browser process to show the lock screen.
  info.can_lock_screen = false;
  info.should_lock_screen_automatically = false;
  info.state = session_manager::SessionState::ACTIVE;
  controller_->SetSessionInfo(info);
  controller_->NotifyFirstSessionReady();
}

void LumenSessionControllerClient::RequestLockScreen() {}

void LumenSessionControllerClient::RequestSignOut() {}

void LumenSessionControllerClient::RequestRestartForUpdate() {}

void LumenSessionControllerClient::AttemptRestartChrome() {}

void LumenSessionControllerClient::SwitchActiveUser(const AccountId&) {}

void LumenSessionControllerClient::CycleActiveUser(ash::CycleUserDirection) {}

void LumenSessionControllerClient::ShowMultiProfileLogin() {}

PrefService* LumenSessionControllerClient::GetSigninScreenPrefService() {
  return signin_prefs_.get();
}

PrefService* LumenSessionControllerClient::GetUserPrefService(
    const AccountId& account_id) {
  return account_id == account_id_ ? user_prefs_.get() : nullptr;
}

base::FilePath LumenSessionControllerClient::GetProfilePath(const AccountId&) {
  return base::FilePath();
}

std::tuple<bool, bool> LumenSessionControllerClient::IsEligibleForSeaPen(
    const AccountId&) {
  return std::make_tuple(false, false);
}

std::optional<int> LumenSessionControllerClient::GetExistingUsersCount() const {
  return 1;
}

}  // namespace kibaos
