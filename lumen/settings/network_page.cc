// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/settings/network_page.h"

#include <memory>
#include <utility>

#include "base/functional/bind.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "chromeos/ash/components/network/network_handler.h"
#include "chromeos/ash/components/network/network_handler_callbacks.h"
#include "chromeos/ash/components/network/network_state.h"
#include "chromeos/ash/components/network/network_state_handler.h"
#include "chromeos/ash/components/network/network_type_pattern.h"
#include "chromeos/ash/components/network/technology_state_controller.h"
#include "lumen/settings/settings_common.h"
#include "ui/views/layout/box_layout_view.h"

namespace kibaos::settings {

namespace {

std::u16string NetworkName(const ash::NetworkState* network) {
  std::u16string name = base::UTF8ToUTF16(network->name());
  if (name.empty()) {
    name = base::UTF8ToUTF16(network->type());
  }
  if (name.empty()) {
    name = u"Network";
  }
  return name;
}

}  // namespace

NetworkPage::NetworkPage() = default;
NetworkPage::~NetworkPage() = default;

std::u16string NetworkPage::Title() const {
  return u"Network";
}

std::vector<std::u16string> NetworkPage::Keywords() const {
  return {u"wi-fi", u"wifi", u"internet", u"wireless", u"connection"};
}

void NetworkPage::Build(views::View* parent) {
  auto* column = static_cast<views::BoxLayoutView*>(parent);
  auto* network = AddCard(column, u"Network");
  auto* wifi_row = AddRow(network, u"Wi-Fi");
  wifi_toggle_ = AddToggle(
      wifi_row, u"Wi-Fi",
      base::BindRepeating(&NetworkPage::OnWifiToggle,
                          weak_factory_.GetWeakPtr()));
  network_status_ = AddStatusLabel(network, u"Checking network state...");
}

void NetworkPage::Refresh() {
  if (!wifi_toggle_ || !network_status_) {
    return;
  }
  if (!ash::NetworkHandler::IsInitialized() ||
      !ash::NetworkHandler::Get() ||
      !ash::NetworkHandler::Get()->network_state_handler()) {
    wifi_toggle_->SetEnabled(false);
    wifi_toggle_->SetIsOn(false);
    network_status_->SetText(u"Network state is not available.");
    return;
  }
  ash::NetworkStateHandler* handler =
      ash::NetworkHandler::Get()->network_state_handler();

  const ash::NetworkStateHandler::TechnologyState state =
      handler->GetTechnologyState(ash::NetworkTypePattern::WiFi());
  const bool controllable =
      state != ash::NetworkStateHandler::TECHNOLOGY_UNAVAILABLE &&
      state != ash::NetworkStateHandler::TECHNOLOGY_PROHIBITED &&
      state != ash::NetworkStateHandler::TECHNOLOGY_UNINITIALIZED;
  wifi_toggle_->SetEnabled(controllable);
  wifi_toggle_->SetIsOn(
      state == ash::NetworkStateHandler::TECHNOLOGY_ENABLED ||
      state == ash::NetworkStateHandler::TECHNOLOGY_ENABLING);

  const ash::NetworkState* default_network = handler->DefaultNetwork();
  std::u16string status;
  switch (state) {
    case ash::NetworkStateHandler::TECHNOLOGY_UNAVAILABLE:
      status = u"Wi-Fi is not available.";
      break;
    case ash::NetworkStateHandler::TECHNOLOGY_PROHIBITED:
      status = u"Wi-Fi is disabled by policy.";
      break;
    case ash::NetworkStateHandler::TECHNOLOGY_UNINITIALIZED:
      status = u"Wi-Fi is starting.";
      break;
    case ash::NetworkStateHandler::TECHNOLOGY_DISABLING:
      status = u"Wi-Fi is turning off.";
      break;
    case ash::NetworkStateHandler::TECHNOLOGY_AVAILABLE:
      status = u"Wi-Fi is off.";
      break;
    case ash::NetworkStateHandler::TECHNOLOGY_ENABLING:
      status = u"Wi-Fi is turning on.";
      break;
    case ash::NetworkStateHandler::TECHNOLOGY_ENABLED:
      if (!default_network) {
        status = u"Wi-Fi is on. No network is connected.";
      } else {
        status = NetworkName(default_network);
        if (default_network->IsConnectedState()) {
          status += u" - Connected";
        } else if (default_network->IsConnectingState()) {
          status += u" - Connecting";
        } else {
          status += u" - Not connected";
        }
      }
      break;
  }

  if (state != ash::NetworkStateHandler::TECHNOLOGY_ENABLED && default_network) {
    status += u" Current network: " + NetworkName(default_network);
  }
  network_status_->SetText(status);
}

void NetworkPage::OnWifiToggle() {
  if (!ash::NetworkHandler::IsInitialized() || !ash::NetworkHandler::Get() ||
      !ash::NetworkHandler::Get()->network_state_handler()) {
    Refresh();
    return;
  }
  ash::NetworkStateHandler* state_handler =
      ash::NetworkHandler::Get()->network_state_handler();
  ash::TechnologyStateController* technology_controller =
      state_handler
          ? ash::NetworkHandler::Get()->technology_state_controller()
          : nullptr;
  if (!state_handler || !technology_controller) {
    Refresh();
    return;
  }
  const ash::NetworkStateHandler::TechnologyState state =
      state_handler->GetTechnologyState(ash::NetworkTypePattern::WiFi());
  if (state == ash::NetworkStateHandler::TECHNOLOGY_UNAVAILABLE ||
      state == ash::NetworkStateHandler::TECHNOLOGY_PROHIBITED ||
      state == ash::NetworkStateHandler::TECHNOLOGY_UNINITIALIZED) {
    Refresh();
    return;
  }
  const bool enabled =
      state == ash::NetworkStateHandler::TECHNOLOGY_ENABLED ||
      state == ash::NetworkStateHandler::TECHNOLOGY_ENABLING;
  technology_controller->SetTechnologiesEnabled(
      ash::NetworkTypePattern::WiFi(), !enabled,
      ash::network_handler::ErrorCallback());
  Refresh();
}

}  // namespace kibaos::settings
