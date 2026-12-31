// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/settings/notifications_page.h"

#include <memory>
#include <utility>

#include "base/functional/bind.h"
#include "lumen/settings/settings_common.h"
#include "ui/message_center/message_center.h"
#include "ui/views/layout/box_layout_view.h"

namespace kibaos::settings {

NotificationsPage::NotificationsPage() = default;
NotificationsPage::~NotificationsPage() = default;

std::u16string NotificationsPage::Title() const {
  return u"Notifications";
}

std::vector<std::u16string> NotificationsPage::Keywords() const {
  return {u"do not disturb", u"quiet", u"alerts", u"banners"};
}

void NotificationsPage::Build(views::View* parent) {
  auto* column = static_cast<views::BoxLayoutView*>(parent);
  auto* notifications = AddCard(column, u"Notifications");
  auto* dnd_row = AddRow(notifications, u"Do Not Disturb");
  dnd_toggle_ = AddToggle(
      dnd_row, u"Do Not Disturb",
      base::BindRepeating(&NotificationsPage::OnDndToggle,
                          weak_factory_.GetWeakPtr()));
}

void NotificationsPage::Refresh() {
  if (!dnd_toggle_) {
    return;
  }
  message_center::MessageCenter* message_center =
      message_center::MessageCenter::Get();
  const bool available = message_center != nullptr;
  dnd_toggle_->SetEnabled(available);
  dnd_toggle_->SetIsOn(available && message_center->IsQuietMode());
}

void NotificationsPage::OnDndToggle() {
  message_center::MessageCenter* message_center =
      message_center::MessageCenter::Get();
  if (!message_center) {
    Refresh();
    return;
  }
  message_center->SetQuietMode(!message_center->IsQuietMode());
  Refresh();
}

}  // namespace kibaos::settings
