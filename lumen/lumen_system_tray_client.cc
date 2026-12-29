// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/lumen_system_tray_client.h"

#include "lumen/lumen_settings_window.h"

namespace kibaos {

LumenSystemTrayClient::LumenSystemTrayClient() = default;

LumenSystemTrayClient::~LumenSystemTrayClient() = default;

// LDE has one native Settings window; every settings request opens it.
void LumenSystemTrayClient::ShowSettings(int64_t display_id) {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowAccountSettings() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowBluetoothSettings() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowBluetoothSettings(const std::string& device_id) {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowBluetoothPairingDialog(
    std::optional<std::string_view> device_address) {
  // The Settings window owns Bluetooth pairing in LDE.
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowDateSettings() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowSetTimeDialog() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowDisplaySettings() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowDarkModeSettings() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowStorageSettings() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowPowerSettings() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowPrivacyAndSecuritySettings() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowPrivacyHubSettings() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowSpeakOnMuteDetectionSettings() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowSmartPrivacySettings() {
  ShowLumenSettingsWindow();
}

// Browser-only pages: LDE has no browser, so there is nowhere to open them.
void LumenSystemTrayClient::ShowChromeSlow() {}

void LumenSystemTrayClient::ShowIMESettings() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowConnectedDevicesSettings() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowTetherNetworkSettings() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowWifiSyncSettings() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowAboutChromeOS() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowAboutChromeOSDetails() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowAccessibilityHelp() {}

void LumenSystemTrayClient::ShowAccessibilitySettings() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowColorCorrectionSettings() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowGestureEducationHelp() {}

void LumenSystemTrayClient::ShowPaletteHelp() {}

void LumenSystemTrayClient::ShowPaletteSettings() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowEnterpriseInfo() {}

void LumenSystemTrayClient::ShowNetworkConfigure(const std::string& network_id) {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowNetworkCreate(const std::string& type) {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowSettingsCellularSetup(bool show_psim_flow) {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowMobileDataSubpage() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowSettingsSimUnlock() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowApnSubpage(const std::string& network_id) {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowThirdPartyVpnCreate(
    const std::string& extension_id) {
  // LDE has no extension-backed VPN providers.
}

void LumenSystemTrayClient::ShowArcVpnCreate(const std::string& app_id) {
  // LDE has no ARC VPN providers.
}

void LumenSystemTrayClient::ShowNetworkSettings(const std::string& network_id) {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowHotspotSubpage() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowMultiDeviceSetup() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowFirmwareUpdate() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::SetLocaleAndExit(
    const std::string& locale_iso_code) {
  // LDE has no session-exit locale switch flow.
}

void LumenSystemTrayClient::ShowAccessCodeCastingDialog(
    AccessCodeCastDialogOpenLocation open_location) {
  // Casting is a browser feature and LDE has no browser.
}

void LumenSystemTrayClient::ShowCalendarEvent(
    const std::optional<GURL>& event_url,
    const base::Time& date,
    bool& opened_pwa,
    GURL& finalized_event_url) {
  // No calendar PWA or browser tab exists in LDE.
  opened_pwa = false;
  finalized_event_url = GURL();
}

void LumenSystemTrayClient::ShowVideoConference(
    const GURL& video_conference_url) {
  // Video conferencing opens in a browser, which LDE does not have.
}

void LumenSystemTrayClient::ShowChannelInfoAdditionalDetails() {}

void LumenSystemTrayClient::ShowChannelInfoGiveFeedback() {}

void LumenSystemTrayClient::ShowAudioSettings() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowEolInfoPage() {}

bool LumenSystemTrayClient::IsUserFeedbackEnabled() {
  return false;
}

void LumenSystemTrayClient::ShowGraphicsTabletSettings() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowMouseSettings() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowTouchpadSettings() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowRemapKeysSubpage(int device_id) {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowYouTubeMusicPremiumPage() {}

void LumenSystemTrayClient::ShowChromebookPerksYouTubePage() {}

void LumenSystemTrayClient::ShowKeyboardSettings() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowPointingStickSettings() {
  ShowLumenSettingsWindow();
}

void LumenSystemTrayClient::ShowNearbyShareSettings() {
  ShowLumenSettingsWindow();
}

}  // namespace kibaos
