// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_SETTINGS_NETWORK_PAGE_H_
#define LUMEN_SETTINGS_NETWORK_PAGE_H_

#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "lumen/settings/settings_page.h"
#include "ui/views/controls/button/toggle_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/box_layout_view.h"

namespace kibaos::settings {

// Network: Wi-Fi on or off, and what the computer is connected to.
class NetworkPage : public SettingsPage {
 public:
  NetworkPage();
  ~NetworkPage() override;

  // SettingsPage:
  std::u16string Title() const override;
  std::vector<std::u16string> Keywords() const override;
  void Build(views::View* parent) override;
  void Refresh() override;
  void ApplyColors() override;

 private:
  void OnWifiToggle();

  raw_ptr<views::BoxLayoutView> wifi_card_ = nullptr;
  raw_ptr<views::BoxLayoutView> connection_card_ = nullptr;
  raw_ptr<views::Label> wifi_title_label_ = nullptr;
  raw_ptr<views::Label> wifi_row_label_ = nullptr;
  raw_ptr<views::Label> connection_title_label_ = nullptr;
  raw_ptr<views::ToggleButton> wifi_toggle_ = nullptr;
  raw_ptr<views::Label> network_status_ = nullptr;
  raw_ptr<views::Label> connection_status_ = nullptr;
  raw_ptr<views::Label> connection_hint_ = nullptr;
  base::WeakPtrFactory<NetworkPage> weak_factory_{this};
};

}  // namespace kibaos::settings

#endif  // LUMEN_SETTINGS_NETWORK_PAGE_H_
