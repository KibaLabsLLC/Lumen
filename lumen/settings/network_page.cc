// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/settings/network_page.h"

#include <memory>
#include <utility>

#include "base/functional/bind.h"
#include "ash/style/switch.h"
#include "base/strings/utf_string_conversions.h"
#include "chromeos/ash/components/network/network_handler.h"
#include "chromeos/ash/components/network/network_handler_callbacks.h"
#include "chromeos/ash/components/network/network_state.h"
#include "chromeos/ash/components/network/network_state_handler.h"
#include "chromeos/ash/components/network/network_type_pattern.h"
#include "chromeos/ash/components/network/technology_state_controller.h"
#include "lumen/settings/settings_common.h"
#include "ui/views/background.h"
#include "ui/views/layout/box_layout_view.h"

namespace kibaos::settings {

namespace {

// A readable name for a network. The service type is an internal word, so the
// fallback shown to the user is plain language.
std::u16string NetworkName(const ash::NetworkState* network) {
  std::u16string name = base::UTF8ToUTF16(network->name());
  if (name.empty()) {
    name = u"your network";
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
  return {u"wi-fi", u"wifi", u"internet", u"wireless", u"connection", u"online",
          u"offline"};
}

void NetworkPage::Build(views::View* parent) {
  auto* column = static_cast<views::BoxLayoutView*>(parent);
  auto* network = AddCard(column, u"Wi-Fi");
  wifi_card_ = network;
  if (!network->children().empty()) {
    wifi_title_label_ =
        static_cast<views::Label*>(network->children().front().get());
  }
  auto* wifi_row = AddRow(network, u"Wi-Fi");
  if (!wifi_row->children().empty()) {
    wifi_row_label_ = static_cast<views::Label*>(wifi_row->children().front().get());
  }
  wifi_toggle_ = AddToggle(
      wifi_row, u"Wi-Fi",
      base::BindRepeating(&NetworkPage::OnWifiToggle,
                          weak_factory_.GetWeakPtr()));
  network_status_ = AddStatusLabel(network, u"Checking Wi-Fi…");

  auto* connection = AddCard(column, u"Current connection");
  connection_card_ = connection;
  if (!connection->children().empty()) {
    connection_title_label_ =
        static_cast<views::Label*>(connection->children().front().get());
  }
  connection_status_ = AddStatusLabel(connection, u"Checking connection…");
  connection_hint_ = AddStatusLabel(connection, std::u16string());
  connection_hint_->SetVisible(false);
}

void NetworkPage::Refresh() {
  if (!wifi_toggle_ || !network_status_ || !connection_status_ ||
      !connection_hint_) {
    return;
  }

  if (!ash::NetworkHandler::IsInitialized() ||
      !ash::NetworkHandler::Get() ||
      !ash::NetworkHandler::Get()->network_state_handler()) {
    wifi_toggle_->SetEnabled(false);
    wifi_toggle_->SetIsOn(false);
    network_status_->SetText(
        u"Wi-Fi is not available right now. Restart the computer and try "
        u"again.");
    connection_status_->SetText(u"No network information");
    connection_hint_->SetText(
        u"Restart the computer if this message stays here.");
    connection_hint_->SetVisible(true);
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
      status = u"Wi-Fi is not available on this computer.";
      break;
    case ash::NetworkStateHandler::TECHNOLOGY_PROHIBITED:
      status =
          u"Wi-Fi is turned off by your organization and cannot be changed "
          u"here. Contact your support team if you need Wi-Fi.";
      break;
    case ash::NetworkStateHandler::TECHNOLOGY_UNINITIALIZED:
      status = u"Wi-Fi is starting…";
      break;
    case ash::NetworkStateHandler::TECHNOLOGY_DISABLING:
      status = u"Wi-Fi is turning off…";
      break;
    case ash::NetworkStateHandler::TECHNOLOGY_AVAILABLE:
      status = u"Wi-Fi is off. Turn it on to connect to a network.";
      break;
    case ash::NetworkStateHandler::TECHNOLOGY_ENABLING:
      status = u"Wi-Fi is turning on…";
      break;
    case ash::NetworkStateHandler::TECHNOLOGY_ENABLED:
      if (!default_network) {
        status =
            u"Not connected. Pick a network from the top bar to go online.";
      } else if (default_network->IsConnectedState()) {
        status = u"Connected to " + NetworkName(default_network);
      } else if (default_network->IsConnectingState()) {
        status = u"Connecting to " + NetworkName(default_network) + u"…";
      } else {
        status = u"Not connected to " + NetworkName(default_network) +
                 u". Pick another network from the top bar.";
      }
      break;
  }
  network_status_->SetText(status);

  // The connection card says where the computer is now and what to do next.
  std::u16string connection;
  std::u16string hint;
  if (state == ash::NetworkStateHandler::TECHNOLOGY_UNAVAILABLE) {
    connection = u"Wi-Fi is not available";
    hint = u"Connect the computer to a wired network, or use a USB Wi-Fi "
           u"device.";
  } else if (state == ash::NetworkStateHandler::TECHNOLOGY_PROHIBITED) {
    connection = u"Wi-Fi is managed by your organization";
    hint = u"Contact your support team to change your Wi-Fi settings.";
  } else if (state == ash::NetworkStateHandler::TECHNOLOGY_AVAILABLE ||
             state == ash::NetworkStateHandler::TECHNOLOGY_DISABLING) {
    connection = u"No network connected";
    hint = u"Turn on Wi-Fi above, then pick a network from the top bar.";
  } else if (state == ash::NetworkStateHandler::TECHNOLOGY_UNINITIALIZED ||
             state == ash::NetworkStateHandler::TECHNOLOGY_ENABLING) {
    connection = u"Getting Wi-Fi ready…";
    hint = u"This usually takes a few seconds.";
  } else if (default_network && default_network->IsConnectedState()) {
    connection = u"Connected to " + NetworkName(default_network);
    hint = u"You are online. Open an app from the dock to get started.";
  } else if (default_network && default_network->IsConnectingState()) {
    connection = u"Connecting to " + NetworkName(default_network) + u"…";
    hint = u"This usually takes a few seconds.";
  } else if (default_network) {
    connection = u"Not connected to " + NetworkName(default_network);
    hint = u"Pick another network from the top bar to go online.";
  } else {
    connection = u"No network connected";
    hint = u"Pick a network from the top bar to go online.";
  }
  connection_status_->SetText(connection);
  connection_hint_->SetText(hint);
  connection_hint_->SetVisible(!hint.empty());
}

void NetworkPage::ApplyColors() {
  const bool dark = IsDarkMode();
  for (views::BoxLayoutView* card : {wifi_card_.get(), connection_card_.get()}) {
    if (card) {
      card->SetBackground(
          views::CreateRoundedRectBackground(CardColor(dark), kCardRadius));
    }
  }
  if (wifi_title_label_) {
    wifi_title_label_->SetEnabledColor(TextColor(dark));
  }
  if (wifi_row_label_) {
    wifi_row_label_->SetEnabledColor(TextColor(dark));
  }
  if (connection_title_label_) {
    connection_title_label_->SetEnabledColor(TextColor(dark));
  }
  if (network_status_) {
    network_status_->SetEnabledColor(MutedTextColor(dark));
  }
  if (connection_status_) {
    connection_status_->SetEnabledColor(MutedTextColor(dark));
  }
  if (connection_hint_) {
    connection_hint_->SetEnabledColor(MutedTextColor(dark));
  }
  if (wifi_toggle_) {
    wifi_toggle_->SetTrackOffColor(ControlOffColor(dark));
  }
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
