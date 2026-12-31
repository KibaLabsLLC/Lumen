// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_SETTINGS_NOTIFICATIONS_PAGE_H_
#define LUMEN_SETTINGS_NOTIFICATIONS_PAGE_H_

#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "lumen/settings/settings_page.h"
#include "ui/views/controls/button/toggle_button.h"

namespace kibaos::settings {

// Notifications: Do Not Disturb and the current quiet-mode state.
class NotificationsPage : public SettingsPage {
 public:
  NotificationsPage();
  ~NotificationsPage() override;

  // SettingsPage:
  std::u16string Title() const override;
  std::vector<std::u16string> Keywords() const override;
  void Build(views::View* parent) override;
  void Refresh() override;

 private:
  void OnDndToggle();

  raw_ptr<views::ToggleButton> dnd_toggle_ = nullptr;
  base::WeakPtrFactory<NotificationsPage> weak_factory_{this};
};

}  // namespace kibaos::settings

#endif  // LUMEN_SETTINGS_NOTIFICATIONS_PAGE_H_
