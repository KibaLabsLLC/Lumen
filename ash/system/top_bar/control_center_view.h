// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_SYSTEM_TOP_BAR_CONTROL_CENTER_VIEW_H_
#define ASH_SYSTEM_TOP_BAR_CONTROL_CENTER_VIEW_H_

#include <cstdint>
#include <optional>
#include <string>

#include "ash/ash_export.h"
#include "ash/public/cpp/style/color_mode_observer.h"
#include "ash/system/power/power_status.h"
#include "ash/system/top_bar/kiba_media_controller.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/timer/timer.h"
#include "chromeos/ash/components/audio/cras_audio_handler.h"
#include "chromeos/ash/components/network/network_state_handler_observer.h"
#include "chromeos/ash/services/bluetooth_config/public/mojom/cros_bluetooth_config.mojom.h"
#include "chromeos/dbus/power/power_manager_client.h"
#include "mojo/public/cpp/bindings/receiver.h"
#include "mojo/public/cpp/bindings/remote.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/message_center/message_center_observer.h"
#include "ui/views/view.h"

namespace gfx {
class Canvas;
}  // namespace gfx

namespace ui {
class MouseEvent;
}  // namespace ui

namespace ash {

class DarkLightModeControllerImpl;

// The KibaOS control center panel contents:
//   - five rounded quick-setting tiles (Wi-Fi, Bluetooth, Do Not Disturb,
//     Dark Mode, Settings),
//   - brightness and volume sliders,
//   - a media row for the active MPRIS media player (live title, artist and
//     working transport buttons), or a friendly empty hint when there is none,
//   - a footer with battery, network and date/time.
// The panel is drawn in one custom-painted view so the geometry and Material 3
// surfaces stay on the design grid. The same layout paints a light palette
// and a dark palette, chosen from the current color mode.
class ASH_EXPORT ControlCenterView
    : public views::View,
      public PowerStatus::Observer,
      public CrasAudioHandler::AudioObserver,
      public chromeos::PowerManagerClient::Observer,
      public message_center::MessageCenterObserver,
      public NetworkStateHandlerObserver,
      public bluetooth_config::mojom::SystemPropertiesObserver,
      public KibaMediaController::Observer,
      public ColorModeObserver {
 public:
  ControlCenterView();
  ControlCenterView(const ControlCenterView&) = delete;
  ControlCenterView& operator=(const ControlCenterView&) = delete;
  ~ControlCenterView() override;

  // views::View:
  gfx::Size CalculatePreferredSize(
      const views::SizeBounds& available_size) const override;
  void OnPaint(gfx::Canvas* canvas) override;
  bool OnMousePressed(const ui::MouseEvent& event) override;
  bool OnMouseDragged(const ui::MouseEvent& event) override;
  void OnMouseReleased(const ui::MouseEvent& event) override;
  void OnMouseCaptureLost() override;

 private:
  enum class DragTarget { kNone, kBrightness, kVolume };

  void OnMinuteTimer();
  // Arms the timer for the next minute boundary, not a fixed one-second tick.
  void ScheduleMinuteUpdate();
  void UpdateFooterClock();
  void UpdateFooterBattery();
  void UpdateFooterNetwork();
  void UpdateWiFiState();
  void UpdateDndState();
  void UpdateDarkModeState();
  void RefreshPlatformState();
  // Loads the pack icons once in the constructor, so OnPaint never reads an
  // icon theme from disk or decodes a PNG. A missing or invalid icon stays
  // null and OnPaint draws its painted glyph instead.
  void LoadPanelIcons();

  // Reads the current slider values from the platform. Returns true when the
  // value changed and a repaint is needed.
  bool UpdateVolumeState();
  bool UpdateBrightnessFromPercent(double percent);
  void RequestBrightnessState();
  void OnBrightnessPercent(std::optional<double> percent);

  // Sets one slider from a local x coordinate and notifies the platform.
  void SetSliderFromX(DragTarget target, int x, bool notify_platform);
  void ApplyBrightness();
  void ApplyVolume();
  void SetWiFiEnabled(bool enabled);
  void SetBluetoothEnabled(bool enabled);
  void ToggleTile(int index);

  // PowerStatus::Observer:
  void OnPowerStatusChanged() override;

  // CrasAudioHandler::AudioObserver:
  void OnOutputNodeVolumeChanged(uint64_t node_id, int volume) override;
  void OnOutputMuteChanged(bool mute_on) override;
  void OnAudioNodesChanged() override;
  void OnActiveOutputNodeChanged() override;

  // chromeos::PowerManagerClient::Observer:
  void ScreenBrightnessChanged(
      const power_manager::BacklightBrightnessChange& change) override;

  // message_center::MessageCenterObserver:
  void OnQuietModeChanged(bool in_quiet_mode) override;

  // NetworkStateHandlerObserver:
  void NetworkListChanged() override;
  void DeviceListChanged() override;
  void DefaultNetworkChanged(const NetworkState* network) override;
  void NetworkConnectionStateChanged(const NetworkState* network) override;
  void OnShuttingDown() override;

  // bluetooth_config::mojom::SystemPropertiesObserver:
  void OnPropertiesUpdated(
      bluetooth_config::mojom::BluetoothSystemPropertiesPtr properties) override;

  // KibaMediaController::Observer:
  void OnKibaMediaChanged() override;

  // ColorModeObserver:
  void OnColorModeChanged(bool dark_mode_enabled) override;

  bool wifi_on_ = false;
  bool bluetooth_on_ = false;
  bool bluetooth_modifiable_ = false;
  bool dnd_on_ = false;
  bool dark_mode_on_ = false;
  bool observing_network_ = false;
  bool observing_power_manager_ = false;
  bool observing_audio_ = false;
  bool observing_color_mode_ = false;
  bool brightness_known_ = false;
  bool brightness_request_pending_ = false;

  double brightness_ = 0.0;
  double volume_ = 0.0;

  DragTarget dragging_ = DragTarget::kNone;
  std::u16string footer_clock_;
  std::u16string footer_battery_;
  std::u16string footer_network_;
  bluetooth_config::mojom::BluetoothSystemState bluetooth_state_ =
      bluetooth_config::mojom::BluetoothSystemState::kUnavailable;
  mojo::Remote<bluetooth_config::mojom::CrosBluetoothConfig>
      bluetooth_config_remote_;
  mojo::Receiver<bluetooth_config::mojom::SystemPropertiesObserver>
      bluetooth_properties_observer_{this};
  struct PanelIcons {
    gfx::ImageSkia wifi;
    gfx::ImageSkia bluetooth;
    gfx::ImageSkia dnd;
    gfx::ImageSkia dark_mode;
    gfx::ImageSkia settings;
    gfx::ImageSkia brightness;
    gfx::ImageSkia volume;
    gfx::ImageSkia media_previous;
    gfx::ImageSkia media_play;
    gfx::ImageSkia media_pause;
    gfx::ImageSkia media_next;
    gfx::ImageSkia battery;
    gfx::ImageSkia network;
  };
  raw_ptr<DarkLightModeControllerImpl> color_mode_controller_ = nullptr;
  PanelIcons icons_;
  base::OneShotTimer minute_timer_;
  KibaMediaController media_controller_;
  base::WeakPtrFactory<ControlCenterView> weak_factory_{this};
};

}  // namespace ash

#endif  // ASH_SYSTEM_TOP_BAR_CONTROL_CENTER_VIEW_H_
