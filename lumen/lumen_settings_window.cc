// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/lumen_settings_window.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "ash/public/cpp/night_light_controller.h"
#include "ash/public/cpp/shell_window_ids.h"
#include "ash/public/cpp/style/color_mode_observer.h"
#include "ash/session/session_controller_impl.h"
#include "ash/shell.h"
#include "ash/style/dark_light_mode_controller_impl.h"
#include "ash/style/kibaos_theme.h"
#include "ash/style/switch.h"
#include "ash/system/night_light/night_light_controller_impl.h"
#include "ash/wm/desks/desks_util.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "chromeos/ash/components/audio/cras_audio_handler.h"
#include "chromeos/ash/components/network/network_handler.h"
#include "chromeos/ash/components/network/network_handler_callbacks.h"
#include "chromeos/ash/components/network/network_state.h"
#include "chromeos/ash/components/network/network_state_handler.h"
#include "chromeos/ash/components/network/network_state_handler_observer.h"
#include "chromeos/ash/components/network/network_type_pattern.h"
#include "chromeos/ash/components/network/technology_state_controller.h"
#include "components/version_info/version_info.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/aura/kibaos_window_effects.h"
#include "ui/aura/window.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/display/display.h"
#include "ui/display/manager/display_manager.h"
#include "ui/display/manager/display_manager_observer.h"
#include "ui/display/manager/util/display_manager_util.h"
#include "ui/display/screen.h"
#include "ui/events/event.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/geometry/vector2d.h"
#include "ui/message_center/message_center.h"
#include "ui/message_center/message_center_observer.h"
#include "ui/views/background.h"
#include "ui/views/controls/button/button.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/button/toggle_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/slider.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/layout/box_layout_view.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_delegate.h"

namespace kibaos {

namespace {

constexpr int kWindowWidth = 840;
constexpr int kWindowHeight = 700;
constexpr int kOuterPadding = 24;
constexpr int kColumnSpacing = 18;
constexpr int kCardPadding = 14;
constexpr int kCardSpacing = 8;
constexpr int kRowSpacing = 12;
constexpr float kWindowRadius = 28.0f;
constexpr float kCardRadius = 16.0f;

// Opaque white ChromeOS Material 3 surfaces: a white window, soft grey cards,
// dark text and one blue accent. No surface is glass.
constexpr SkColor kSurfaceColor = SkColorSetRGB(0xFF, 0xFF, 0xFF);
constexpr SkColor kCardColor = SkColorSetRGB(0xF1, 0xF4, 0xF9);
constexpr SkColor kTextColor = ash::kibaos::kMockupText;
constexpr SkColor kMutedTextColor = ash::kibaos::kMockupTextMuted;
constexpr SkColor kAccentColor = ash::kibaos::kMockupActive;
constexpr SkColor kToggleOffColor = SkColorSetRGB(0xE1, 0xE5, 0xEA);

std::u16string DisplayName(const display::Display& display, size_t index) {
  std::u16string name = base::UTF8ToUTF16(display.label());
  if (name.empty()) {
    name = u"Display " + base::NumberToString16(static_cast<int>(index + 1));
  }
  return name;
}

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

class LumenSettingsWindow;
LumenSettingsWindow* g_settings_window = nullptr;

// The title row of the frameless Settings window. Dragging it moves the
// window; the Close button is a child and handles its own clicks.
class SettingsTitleBar : public views::BoxLayoutView {
  METADATA_HEADER(SettingsTitleBar, views::BoxLayoutView)

 public:
  SettingsTitleBar() {
    SetOrientation(views::BoxLayout::Orientation::kHorizontal);
    SetCrossAxisAlignment(views::LayoutAlignment::kCenter);
    SetBetweenChildSpacing(kRowSpacing);
  }

  bool OnMousePressed(const ui::MouseEvent& event) override {
    if (event.IsOnlyLeftMouseButton() && GetWidget()) {
      // Both values are in screen coordinates.
      drag_offset_ = GetWidget()->GetWindowBoundsInScreen().origin() -
                     event.root_location();
      dragging_ = true;
      return true;
    }
    return views::BoxLayoutView::OnMousePressed(event);
  }

  bool OnMouseDragged(const ui::MouseEvent& event) override {
    if (dragging_ && event.IsLeftMouseButton() && GetWidget()) {
      views::Widget* widget = GetWidget();
      aura::Window* window = widget->GetNativeWindow();
      aura::Window* parent = window ? window->parent() : nullptr;
      if (window && parent) {
        const gfx::Rect bounds = widget->GetWindowBoundsInScreen();
        gfx::Point origin = event.root_location() + drag_offset_;

        // Keep the whole window on its display, so the title row can never be
        // dragged off screen.
        const gfx::Rect display = window->GetRootWindow()->GetBoundsInScreen();
        const int max_x =
            std::max(display.x(), display.right() - bounds.width());
        const int max_y =
            std::max(display.y(), display.bottom() - bounds.height());
        origin.set_x(std::clamp(origin.x(), display.x(), max_x));
        origin.set_y(std::clamp(origin.y(), display.y(), max_y));

        // Widget::SetBounds takes parent coordinates, while the pointer and
        // the window bounds above are in screen coordinates.
        const gfx::Rect parent_screen = parent->GetBoundsInScreen();
        widget->SetBounds(gfx::Rect(origin.x() - parent_screen.x(),
                                    origin.y() - parent_screen.y(),
                                    bounds.width(), bounds.height()));
        return true;
      }
    }
    return views::BoxLayoutView::OnMouseDragged(event);
  }

  void OnMouseCaptureLost() override {
    dragging_ = false;
    views::BoxLayoutView::OnMouseCaptureLost();
  }

 private:
  gfx::Vector2d drag_offset_;
  bool dragging_ = false;
};

BEGIN_METADATA(SettingsTitleBar)
END_METADATA

// The single Settings window. It is created on demand and deleted when the
// user closes the window or when CloseLumenSettingsWindow() is called.
class LumenSettingsWindow : public views::WidgetDelegate,
                            public views::SliderListener,
                            public ash::ColorModeObserver,
                            public message_center::MessageCenterObserver,
                            public ash::NetworkStateHandlerObserver,
                            public ash::CrasAudioHandler::AudioObserver,
                            public ash::NightLightController::Observer,
                            public display::DisplayManagerObserver {
 public:
  LumenSettingsWindow() {
    set_internal_name("KibaoSettings");
    SetTitle(u"Settings");
    SetAccessibleTitle(u"Settings");
    // The window is a KibaOS frameless panel with its own Close button, so
    // Ash does not add system window controls or a Views frame.
    SetCanMinimize(false);
    SetCanMaximize(false);
    SetCanResize(false);

    BuildUi();
    InitWidget();
    RegisterObservers();
    RefreshAll();
  }

  LumenSettingsWindow(const LumenSettingsWindow&) = delete;
  LumenSettingsWindow& operator=(const LumenSettingsWindow&) = delete;

  ~LumenSettingsWindow() override {
    weak_factory_.InvalidateWeakPtrs();
    RemoveObservers();
    CloseWidget();
    widget_.reset();
    contents_ = nullptr;
  }

  views::Widget* widget() const { return widget_.get(); }
  bool IsOpen() const { return widget_ && !widget_->IsClosed(); }

  // views::WidgetDelegate:
  std::u16string GetWindowTitle() const override { return u"Settings"; }
  std::string GetWindowName() const override { return "KibaoSettings"; }
  views::View* GetContentsView() override { return contents_; }

  void Show() {
    if (!IsOpen()) {
      return;
    }
    if (!widget_->IsVisible()) {
      // Centre the window on the primary display in root coordinates.
      gfx::Rect screen;
      if (ash::Shell::HasInstance()) {
        if (aura::Window* root = ash::Shell::GetPrimaryRootWindow()) {
          screen = root->GetBoundsInRootWindow();
        }
      }
      if (screen.IsEmpty()) {
        screen = gfx::Rect(kWindowWidth, kWindowHeight);
      }
      const int width =
          std::min(kWindowWidth, std::max(360, screen.width() - 48));
      const int height =
          std::min(kWindowHeight, std::max(300, screen.height() - 96));
      gfx::Rect bounds(
          screen.x() + (screen.width() - width) / 2,
          screen.y() + std::max(48, (screen.height() - height) / 2), width,
          height);
      // Widget::SetBounds takes the parent container's coordinates, not the
      // root window's.
      aura::Window* window = widget_->GetNativeWindow();
      aura::Window* parent = window ? window->parent() : nullptr;
      if (parent) {
        const gfx::Rect parent_in_root = parent->GetBoundsInRootWindow();
        bounds.Offset(-parent_in_root.x(), -parent_in_root.y());
      }
      widget_->SetBounds(bounds);
    }
    widget_->Show();
    if (IsOpen()) {
      widget_->Activate();
    }
  }

  void WidgetIsZombie(views::Widget* widget) override {
    if (widget != widget_.get()) {
      return;
    }
    // The native window went away while the client still owns the Widget. Let
    // the event loop finish the close before the singleton is deleted.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&LumenSettingsWindow::DeleteIfClosed,
                                  weak_factory_.GetWeakPtr()));
  }

  // views::SliderListener:
  void SliderValueChanged(views::Slider* /*sender*/,
                          float value,
                          float /*old_value*/,
                          views::SliderChangeReason reason) override {
    ash::CrasAudioHandler* audio_handler = GetAudioHandler();
    if (reason != views::SliderChangeReason::kByUser || updating_volume_ ||
        !audio_handler) {
      return;
    }
    const int percent = static_cast<int>(
        std::lround(std::clamp(value, 0.0f, 1.0f) * 100.0f));
    audio_handler->SetOutputVolumePercent(percent);
    if (volume_status_) {
      volume_status_->SetText(u"Output volume: " +
                              base::NumberToString16(percent) + u"%");
    }
  }

  // ash::ColorModeObserver:
  void OnColorModeChanged(bool dark_mode_enabled) override {
    if (dark_mode_toggle_) {
      dark_mode_toggle_->SetIsOn(dark_mode_enabled);
    }
  }

  // message_center::MessageCenterObserver:
  void OnQuietModeChanged(bool in_quiet_mode) override {
    if (dnd_toggle_) {
      dnd_toggle_->SetIsOn(in_quiet_mode);
    }
  }

  // ash::NetworkStateHandlerObserver:
  void NetworkListChanged() override { RefreshNetwork(); }
  void DeviceListChanged() override { RefreshNetwork(); }
  void DefaultNetworkChanged(const ash::NetworkState* /*network*/) override {
    RefreshNetwork();
  }
  void NetworkConnectionStateChanged(
      const ash::NetworkState* /*network*/) override {
    RefreshNetwork();
  }
  void OnShuttingDown() override {
    observing_network_ = false;
    network_state_handler_ = nullptr;
  }

  // ash::CrasAudioHandler::AudioObserver:
  void OnOutputNodeVolumeChanged(uint64_t /*node_id*/,
                                 int /*volume*/) override {
    RefreshSound();
  }
  void OnOutputMuteChanged(bool /*mute_on*/) override { RefreshSound(); }
  void OnAudioNodesChanged() override { RefreshSound(); }
  void OnActiveOutputNodeChanged() override { RefreshSound(); }

  // ash::NightLightController::Observer:
  void OnNightLightEnabledChanged(bool enabled) override {
    if (night_light_toggle_) {
      night_light_toggle_->SetIsOn(enabled);
    }
  }

  // display::DisplayManagerObserver:
  void OnDisplaysInitialized() override { RefreshDisplays(); }
  void OnDidProcessDisplayChanges(
      const display::DisplayManagerObserver::DisplayConfigurationChange&
          /*configuration_change*/) override {
    RefreshDisplays();
  }
  void OnDidApplyDisplayChanges() override { RefreshDisplays(); }

 private:
  // Returns the audio handler only while it is the live instance, so a stale
  // pointer after an audio restart is never dereferenced.
  ash::CrasAudioHandler* GetAudioHandler() const {
    ash::CrasAudioHandler* handler = ash::CrasAudioHandler::Get();
    return handler && handler == audio_handler_ ? handler : nullptr;
  }

  // Returns the live network state handler, or null when the network stack is
  // gone or was rebuilt.
  ash::NetworkStateHandler* GetNetworkStateHandler() const {
    if (!network_handler_ || !ash::NetworkHandler::IsInitialized() ||
        ash::NetworkHandler::Get() != network_handler_) {
      return nullptr;
    }
    return network_handler_->network_state_handler();
  }

  // Returns the Night Light controller only while the shell still owns it.
  ash::NightLightControllerImpl* GetNightLight() const {
    if (!night_light_ || !ash::Shell::HasInstance() ||
        ash::Shell::Get()->night_light_controller() != night_light_) {
      return nullptr;
    }
    return night_light_;
  }

  // Closes the native window now, if it is still open. The Widget itself is
  // destroyed by the owner right after this call.
  void CloseWidget() {
    if (widget_ && !widget_->IsClosed()) {
      widget_->CloseNow();
    }
  }

  void InitWidget() {
    // Use the same frameless panel recipe as the other KibaOS surfaces: the
    // window is a child of the shell desktop container, has no Views frame,
    // and paints its own opaque white rounded panel.
    views::Widget::InitParams params(
        views::Widget::InitParams::CLIENT_OWNS_WIDGET,
        views::Widget::InitParams::TYPE_WINDOW_FRAMELESS);
    params.delegate = this;
    params.name = "KibaoSettings";
    params.bounds = gfx::Rect(0, 0, kWindowWidth, kWindowHeight);
    params.opacity = views::Widget::InitParams::WindowOpacity::kTranslucent;
    params.shadow_type = views::Widget::InitParams::ShadowType::kNone;
    if (ash::Shell::HasInstance()) {
      aura::Window* root = ash::Shell::GetPrimaryRootWindow();
      params.context = root;
      if (root) {
        if (aura::Window* parent = ash::Shell::GetContainer(
                root, ash::desks_util::GetActiveDeskContainerId())) {
          params.parent = parent;
        }
      }
    }
    widget_ = std::make_unique<views::Widget>();
    widget_->Init(std::move(params));
    if (widget_->GetNativeWindow()) {
      aura::kibaos::SurfaceStyle style =
          aura::kibaos::SurfaceStyleForLayer(
              aura::kibaos::SurfaceLayer::kOverlay);
      style.corner_radius = kWindowRadius;
      style.backdrop_blur_sigma = 0.0f;
      style.surface_alpha = 1.0f;
      aura::kibaos::ApplySurfaceStyle(widget_->GetNativeWindow(), style);
    }
  }

  views::BoxLayoutView* AddCard(views::BoxLayoutView* column,
                                const std::u16string& title) {
    auto* card = column->AddChildView(std::make_unique<views::BoxLayoutView>());
    card->SetOrientation(views::BoxLayout::Orientation::kVertical);
    card->SetInsideBorderInsets(gfx::Insets(kCardPadding));
    card->SetBetweenChildSpacing(kCardSpacing);
    card->SetCrossAxisAlignment(views::LayoutAlignment::kStretch);
    card->SetBackground(
        views::CreateRoundedRectBackground(kCardColor, kCardRadius));

    auto* title_label = card->AddChildView(std::make_unique<views::Label>(title));
    title_label->SetFontList(gfx::FontList().DeriveWithSizeDelta(2));
    title_label->SetEnabledColor(kTextColor);
    title_label->SetAutoColorReadabilityEnabled(false);
    return card;
  }

  views::Label* AddStatusLabel(views::BoxLayoutView* card,
                               const std::u16string& text) {
    auto* label = card->AddChildView(std::make_unique<views::Label>(text));
    label->SetFontList(gfx::FontList().DeriveWithSizeDelta(-1));
    label->SetEnabledColor(kMutedTextColor);
    label->SetAutoColorReadabilityEnabled(false);
    label->SetMultiLine(true);
    label->SetMaxLines(6);
    return label;
  }

  views::BoxLayoutView* AddRow(views::BoxLayoutView* card,
                               const std::u16string& label_text) {
    auto* row = card->AddChildView(std::make_unique<views::BoxLayoutView>());
    row->SetOrientation(views::BoxLayout::Orientation::kHorizontal);
    row->SetCrossAxisAlignment(views::LayoutAlignment::kCenter);
    row->SetBetweenChildSpacing(kRowSpacing);

    auto* label = row->AddChildView(std::make_unique<views::Label>(label_text));
    label->SetEnabledColor(kTextColor);
    label->SetAutoColorReadabilityEnabled(false);
    row->SetFlexForView(label, 1);
    return row;
  }

  ash::Switch* AddToggle(views::BoxLayoutView* row,
                         const std::u16string& accessible_name,
                         views::Button::PressedCallback callback) {
    auto* toggle = row->AddChildView(
        std::make_unique<ash::Switch>(std::move(callback)));
    toggle->SetThumbOnColor(SK_ColorWHITE);
    toggle->SetThumbOffColor(SK_ColorWHITE);
    toggle->SetTrackOnColor(kAccentColor);
    toggle->SetTrackOffColor(kToggleOffColor);
    toggle->SetAccessibleName(accessible_name);
    return toggle;
  }

  void BuildUi() {
    auto* root = new views::BoxLayoutView();
    contents_ = root;
    root->SetOrientation(views::BoxLayout::Orientation::kVertical);
    root->SetInsideBorderInsets(gfx::Insets(kOuterPadding));
    root->SetBetweenChildSpacing(kColumnSpacing);
    root->SetCrossAxisAlignment(views::LayoutAlignment::kStretch);
    root->SetBackground(
        views::CreateRoundedRectBackground(kSurfaceColor, kWindowRadius));

    auto* header_row = root->AddChildView(std::make_unique<SettingsTitleBar>());

    auto* heading = header_row->AddChildView(std::make_unique<views::Label>(u"Settings"));
    heading->SetFontList(gfx::FontList().DeriveWithSizeDelta(10));
    heading->SetEnabledColor(kTextColor);
    heading->SetAutoColorReadabilityEnabled(false);
    header_row->SetFlexForView(heading, 1);

    auto* close_button =
        header_row->AddChildView(std::make_unique<views::LabelButton>(
            base::BindRepeating(&LumenSettingsWindow::OnClosePressed,
                                weak_factory_.GetWeakPtr()),
            u"Close"));
    close_button->SetEnabledTextColors(kTextColor);
    close_button->SetBackground(
        views::CreateRoundedRectBackground(kToggleOffColor, 12));
    close_button->SetMinSize(gfx::Size(72, 32));
    close_button->SetAccessibleName(u"Close Settings");

    auto* subtitle = root->AddChildView(std::make_unique<views::Label>(
        u"LumenDE system settings"));
    subtitle->SetFontList(gfx::FontList().DeriveWithSizeDelta(-1));
    subtitle->SetEnabledColor(kMutedTextColor);
    subtitle->SetAutoColorReadabilityEnabled(false);

    auto* columns = root->AddChildView(std::make_unique<views::BoxLayoutView>());
    root->SetFlexForView(columns, 1);
    columns->SetOrientation(views::BoxLayout::Orientation::kHorizontal);
    columns->SetBetweenChildSpacing(kColumnSpacing);
    columns->SetCrossAxisAlignment(views::LayoutAlignment::kStretch);

    auto* left_column = columns->AddChildView(std::make_unique<views::BoxLayoutView>());
    columns->SetFlexForView(left_column, 1);
    left_column->SetOrientation(views::BoxLayout::Orientation::kVertical);
    left_column->SetBetweenChildSpacing(kCardSpacing);
    left_column->SetCrossAxisAlignment(views::LayoutAlignment::kStretch);

    auto* right_column = columns->AddChildView(std::make_unique<views::BoxLayoutView>());
    columns->SetFlexForView(right_column, 1);
    right_column->SetOrientation(views::BoxLayout::Orientation::kVertical);
    right_column->SetBetweenChildSpacing(kCardSpacing);
    right_column->SetCrossAxisAlignment(views::LayoutAlignment::kStretch);

    // Appearance.
    auto* appearance = AddCard(left_column, u"Appearance");
    auto* dark_row = AddRow(appearance, u"Dark Mode");
    dark_mode_toggle_ = AddToggle(
        dark_row, u"Dark Mode",
        base::BindRepeating(&LumenSettingsWindow::OnDarkModeToggle,
                            weak_factory_.GetWeakPtr()));

    // Notifications.
    auto* notifications = AddCard(left_column, u"Notifications");
    auto* dnd_row = AddRow(notifications, u"Do Not Disturb");
    dnd_toggle_ = AddToggle(
        dnd_row, u"Do Not Disturb",
        base::BindRepeating(&LumenSettingsWindow::OnDndToggle,
                            weak_factory_.GetWeakPtr()));

    // Network.
    auto* network = AddCard(left_column, u"Network");
    auto* wifi_row = AddRow(network, u"Wi-Fi");
    wifi_toggle_ = AddToggle(
        wifi_row, u"Wi-Fi",
        base::BindRepeating(&LumenSettingsWindow::OnWifiToggle,
                            weak_factory_.GetWeakPtr()));
    network_status_ = AddStatusLabel(network, u"Checking network state...");

    // Sound.
    auto* sound = AddCard(right_column, u"Sound");
    auto* volume_row = AddRow(sound, u"Output volume");
    volume_status_ = volume_row->AddChildView(std::make_unique<views::Label>());
    volume_status_->SetEnabledColor(kMutedTextColor);
    volume_status_->SetAutoColorReadabilityEnabled(false);

    volume_slider_ = sound->AddChildView(std::make_unique<views::Slider>(this));
    volume_slider_->SetAccessibleName(u"Output volume");
    volume_slider_->SetPreferredSize(gfx::Size(300, 36));
    volume_slider_->SetValueIndicatorRadius(8.0f);

    auto* mute_row = AddRow(sound, u"Mute output");
    mute_toggle_ = AddToggle(
        mute_row, u"Mute output",
        base::BindRepeating(&LumenSettingsWindow::OnMuteToggle,
                            weak_factory_.GetWeakPtr()));

    // Display.
    auto* display = AddCard(right_column, u"Display");
    display_status_ = AddStatusLabel(display, u"Checking displays...");

    auto* night_light_row = AddRow(display, u"Night Light");
    night_light_toggle_ = AddToggle(
        night_light_row, u"Night Light",
        base::BindRepeating(&LumenSettingsWindow::OnNightLightToggle,
                            weak_factory_.GetWeakPtr()));

    mirror_row_ = AddRow(display, u"Mirror displays");
    mirror_row_->SetVisible(false);
    mirror_toggle_ = AddToggle(
        mirror_row_, u"Mirror displays",
        base::BindRepeating(&LumenSettingsWindow::OnMirrorToggle,
                            weak_factory_.GetWeakPtr()));

    // About.
    auto* about = AddCard(right_column, u"About");
    auto* product = about->AddChildView(
        std::make_unique<views::Label>(u"LumenDE (LDE) / KibaOS"));
    product->SetEnabledColor(kTextColor);
    product->SetAutoColorReadabilityEnabled(false);

    const std::u16string version =
        base::UTF8ToUTF16(version_info::GetProductName()) + u" " +
        base::UTF8ToUTF16(version_info::GetVersionNumber());
    auto* version_label = about->AddChildView(std::make_unique<views::Label>(
        u"Base version: " + version));
    version_label->SetFontList(gfx::FontList().DeriveWithSizeDelta(-1));
    version_label->SetEnabledColor(kMutedTextColor);
    version_label->SetAutoColorReadabilityEnabled(false);

    auto* description = about->AddChildView(std::make_unique<views::Label>(
        u"Wayland-native desktop built on Ash, Aura, Views and Chromium's "
        u"compositor. It has no browser, WebUI or JavaScript engine."));
    description->SetFontList(gfx::FontList().DeriveWithSizeDelta(-1));
    description->SetEnabledColor(kMutedTextColor);
    description->SetAutoColorReadabilityEnabled(false);
    description->SetMultiLine(true);
  }

  void RegisterObservers() {
    if (ash::DarkLightModeControllerImpl* dark =
            ash::DarkLightModeControllerImpl::Get()) {
      dark_light_controller_ = dark;
      dark_light_controller_->AddObserver(this);
      observing_dark_mode_ = true;
    }

    if (message_center::MessageCenter* message_center =
            message_center::MessageCenter::Get()) {
      message_center_ = message_center;
      message_center_->AddObserver(this);
      observing_message_center_ = true;
    }

    if (ash::NetworkHandler::IsInitialized()) {
      if (ash::NetworkHandler* network_handler = ash::NetworkHandler::Get()) {
        network_handler_ = network_handler;
        if (ash::NetworkStateHandler* state_handler =
                network_handler->network_state_handler()) {
          network_state_handler_ = state_handler;
          network_state_handler_->AddObserver(this);
          observing_network_ = true;
        }
      }
    }

    if (ash::CrasAudioHandler* audio_handler = ash::CrasAudioHandler::Get()) {
      audio_handler_ = audio_handler;
      audio_handler_->AddAudioObserver(this);
      observing_audio_ = true;
    }

    if (ash::Shell::HasInstance()) {
      if (ash::NightLightControllerImpl* night_light =
              ash::Shell::Get()->night_light_controller()) {
        night_light_ = night_light;
        night_light_->AddObserver(this);
        observing_night_light_ = true;
      }
      if (display::DisplayManager* display_manager =
              ash::Shell::Get()->display_manager()) {
        display_manager_ = display_manager;
        display_manager_->AddDisplayManagerObserver(this);
        observing_displays_ = true;
      }
    }
  }

  void RemoveObservers() {
    if (observing_displays_ && display_manager_ &&
        ash::Shell::HasInstance() &&
        ash::Shell::Get()->display_manager() == display_manager_) {
      display_manager_->RemoveDisplayManagerObserver(this);
    }
    observing_displays_ = false;

    if (observing_night_light_ && night_light_ &&
        ash::Shell::HasInstance() &&
        ash::Shell::Get()->night_light_controller() == night_light_) {
      night_light_->RemoveObserver(this);
    }
    observing_night_light_ = false;

    if (observing_audio_ && audio_handler_ &&
        ash::CrasAudioHandler::Get() == audio_handler_) {
      audio_handler_->RemoveAudioObserver(this);
    }
    observing_audio_ = false;

    if (observing_network_ && network_state_handler_ &&
        ash::NetworkHandler::IsInitialized() &&
        ash::NetworkHandler::Get() == network_handler_) {
      network_state_handler_->RemoveObserver(this);
    }
    observing_network_ = false;

    if (observing_message_center_ && message_center_ &&
        message_center::MessageCenter::Get() == message_center_) {
      message_center_->RemoveObserver(this);
    }
    observing_message_center_ = false;

    if (observing_dark_mode_ && dark_light_controller_ &&
        ash::DarkLightModeControllerImpl::Get() == dark_light_controller_) {
      dark_light_controller_->RemoveObserver(this);
    }
    observing_dark_mode_ = false;
  }

  void RefreshAll() {
    RefreshAppearance();
    RefreshNotifications();
    RefreshNetwork();
    RefreshSound();
    RefreshDisplays();
  }

  void RefreshAppearance() {
    if (!dark_mode_toggle_) {
      return;
    }
    // IsDarkModeEnabled() reads the session controller from Shell, so the
    // controller is only usable while the shell and its session exist.
    const bool available = dark_light_controller_ != nullptr &&
                           ash::Shell::HasInstance() &&
                           ash::Shell::Get()->session_controller() != nullptr;
    dark_mode_toggle_->SetEnabled(available);
    dark_mode_toggle_->SetIsOn(available &&
                               dark_light_controller_->IsDarkModeEnabled());
  }

  void RefreshNotifications() {
    if (!dnd_toggle_) {
      return;
    }
    const bool available = message_center_ != nullptr;
    dnd_toggle_->SetEnabled(available);
    dnd_toggle_->SetIsOn(available && message_center_->IsQuietMode());
  }

  void RefreshNetwork() {
    if (!wifi_toggle_ || !network_status_) {
      return;
    }
    ash::NetworkStateHandler* handler = GetNetworkStateHandler();
    if (!handler) {
      wifi_toggle_->SetEnabled(false);
      wifi_toggle_->SetIsOn(false);
      network_status_->SetText(u"Network state is not available.");
      return;
    }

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

    if (state != ash::NetworkStateHandler::TECHNOLOGY_ENABLED &&
        default_network) {
      status += u" Current network: " + NetworkName(default_network);
    }
    network_status_->SetText(status);
  }

  void RefreshSound() {
    if (!volume_slider_ || !mute_toggle_ || !volume_status_) {
      return;
    }
    ash::CrasAudioHandler* audio_handler = GetAudioHandler();
    if (!audio_handler) {
      volume_slider_->SetEnabled(false);
      mute_toggle_->SetEnabled(false);
      volume_status_->SetText(u"Audio output is not available.");
      return;
    }

    const int volume = std::clamp(audio_handler->GetOutputVolumePercent(), 0, 100);
    updating_volume_ = true;
    volume_slider_->SetValue(volume / 100.0f);
    updating_volume_ = false;
    volume_status_->SetText(u"Output volume: " + base::NumberToString16(volume) +
                            u"%");
    mute_toggle_->SetIsOn(audio_handler->IsOutputMuted());
    mute_toggle_->SetEnabled(true);
    volume_slider_->SetEnabled(true);
  }

  void RefreshDisplays() {
    if (!display_status_ || !night_light_toggle_ || !mirror_row_ ||
        !mirror_toggle_) {
      return;
    }
    display::DisplayManager* display_manager =
        ash::Shell::HasInstance() ? ash::Shell::Get()->display_manager()
                                  : nullptr;
    if (!display_manager) {
      display_status_->SetText(u"Display information is not available.");
      night_light_toggle_->SetEnabled(false);
      night_light_toggle_->SetIsOn(false);
      mirror_row_->SetVisible(false);
      return;
    }

    const auto& displays = display_manager->active_display_list();
    const display::Display primary_display =
        display::Screen::Get() ? display::Screen::Get()->GetPrimaryDisplay()
                               : display::Display();
    std::u16string status;
    for (size_t i = 0; i < displays.size(); ++i) {
      const display::Display& display = displays[i];
      if (!status.empty()) {
        status += u"\n";
      }
      status += DisplayName(display, i);
      const gfx::Size dip_size = display.bounds().size();
      const gfx::Size pixel_size = display.GetSizeInPixel();
      status += u" - " + base::NumberToString16(dip_size.width()) + u"x" +
                base::NumberToString16(dip_size.height());
      if (pixel_size != dip_size) {
        status += u" (";
        status += base::NumberToString16(pixel_size.width()) + u"x" +
                  base::NumberToString16(pixel_size.height()) + u" px)";
      }
      const float scale = display.device_scale_factor();
      status += u", " +
                base::NumberToString16(
                    static_cast<int>(std::lround(scale * 100.0f))) +
                u"% scale";
      if (primary_display.is_valid() && primary_display.id() == display.id()) {
        status += u", primary";
      }
    }
    if (status.empty()) {
      status = u"No active display.";
    }
    if (display_manager->IsInMirrorMode()) {
      status += u"\nMirroring is on.";
    }
    display_status_->SetText(status);

    ash::NightLightControllerImpl* night_light = GetNightLight();
    const bool night_light_available = night_light != nullptr;
    night_light_toggle_->SetEnabled(night_light_available);
    night_light_toggle_->SetIsOn(night_light_available &&
                                 night_light->IsNightLightEnabled());

    const bool can_mirror = display_manager->num_connected_displays() > 1;
    mirror_row_->SetVisible(can_mirror);
    if (can_mirror) {
      mirror_toggle_->SetIsOn(display_manager->IsInMirrorMode());
    }
  }

  void OnClosePressed() {
    if (widget_) {
      widget_->Close();
    }
  }

  void OnDarkModeToggle() {
    // Toggling requires the active user's prefs; without them the controller
    // would dereference a null pref service. Leave the switch in its old
    // state when prefs are not ready yet.
    if (!dark_light_controller_ || !ash::Shell::HasInstance() ||
        !ash::Shell::Get()->session_controller() ||
        !ash::Shell::Get()->session_controller()->GetActivePrefService()) {
      RefreshAppearance();
      return;
    }
    dark_light_controller_->ToggleColorMode();
    RefreshAppearance();
  }

  void OnDndToggle() {
    if (!message_center_) {
      RefreshNotifications();
      return;
    }
    message_center_->SetQuietMode(!message_center_->IsQuietMode());
    RefreshNotifications();
  }

  void OnWifiToggle() {
    if (!ash::NetworkHandler::IsInitialized() || !network_handler_) {
      RefreshNetwork();
      return;
    }
    ash::NetworkStateHandler* state_handler = GetNetworkStateHandler();
    ash::TechnologyStateController* technology_controller =
        state_handler ? network_handler_->technology_state_controller()
                      : nullptr;
    if (!state_handler || !technology_controller) {
      RefreshNetwork();
      return;
    }
    const ash::NetworkStateHandler::TechnologyState state =
        state_handler->GetTechnologyState(ash::NetworkTypePattern::WiFi());
    if (state == ash::NetworkStateHandler::TECHNOLOGY_UNAVAILABLE ||
        state == ash::NetworkStateHandler::TECHNOLOGY_PROHIBITED ||
        state == ash::NetworkStateHandler::TECHNOLOGY_UNINITIALIZED) {
      RefreshNetwork();
      return;
    }
    const bool enabled =
        state == ash::NetworkStateHandler::TECHNOLOGY_ENABLED ||
        state == ash::NetworkStateHandler::TECHNOLOGY_ENABLING;
    technology_controller->SetTechnologiesEnabled(
        ash::NetworkTypePattern::WiFi(), !enabled,
        ash::network_handler::ErrorCallback());
    RefreshNetwork();
  }

  void OnMuteToggle() {
    ash::CrasAudioHandler* audio_handler = GetAudioHandler();
    if (!audio_handler) {
      RefreshSound();
      return;
    }
    audio_handler->SetOutputMute(!audio_handler->IsOutputMuted());
    RefreshSound();
  }

  void OnNightLightToggle() {
    ash::NightLightControllerImpl* night_light = GetNightLight();
    if (!night_light) {
      RefreshDisplays();
      return;
    }
    night_light->Toggle();
    RefreshDisplays();
  }

  void OnMirrorToggle() {
    display::DisplayManager* display_manager =
        ash::Shell::HasInstance() ? ash::Shell::Get()->display_manager()
                                  : nullptr;
    if (!display_manager || display_manager->num_connected_displays() <= 1) {
      RefreshDisplays();
      return;
    }
    display_manager->SetMirrorMode(
        display_manager->IsInMirrorMode() ? display::MirrorMode::kOff
                                          : display::MirrorMode::kNormal,
        std::nullopt);
    RefreshDisplays();
  }

  void DeleteIfClosed() {
    if (!widget_ || widget_->IsClosed()) {
      if (g_settings_window == this) {
        g_settings_window = nullptr;
        delete this;
      }
    }
  }

  raw_ptr<views::BoxLayoutView> contents_ = nullptr;
  std::unique_ptr<views::Widget> widget_;

  raw_ptr<views::ToggleButton> dark_mode_toggle_ = nullptr;
  raw_ptr<views::ToggleButton> dnd_toggle_ = nullptr;
  raw_ptr<views::ToggleButton> wifi_toggle_ = nullptr;
  raw_ptr<views::Slider> volume_slider_ = nullptr;
  raw_ptr<views::Label> volume_status_ = nullptr;
  raw_ptr<views::ToggleButton> mute_toggle_ = nullptr;
  raw_ptr<views::ToggleButton> night_light_toggle_ = nullptr;
  raw_ptr<views::BoxLayoutView> mirror_row_ = nullptr;
  raw_ptr<views::ToggleButton> mirror_toggle_ = nullptr;
  raw_ptr<views::Label> network_status_ = nullptr;
  raw_ptr<views::Label> display_status_ = nullptr;

  raw_ptr<ash::DarkLightModeControllerImpl> dark_light_controller_ = nullptr;
  raw_ptr<message_center::MessageCenter> message_center_ = nullptr;
  raw_ptr<ash::NetworkHandler> network_handler_ = nullptr;
  raw_ptr<ash::NetworkStateHandler> network_state_handler_ = nullptr;
  raw_ptr<ash::CrasAudioHandler> audio_handler_ = nullptr;
  raw_ptr<ash::NightLightControllerImpl> night_light_ = nullptr;
  raw_ptr<display::DisplayManager> display_manager_ = nullptr;

  bool observing_dark_mode_ = false;
  bool observing_message_center_ = false;
  bool observing_network_ = false;
  bool observing_audio_ = false;
  bool observing_night_light_ = false;
  bool observing_displays_ = false;
  bool updating_volume_ = false;

  base::WeakPtrFactory<LumenSettingsWindow> weak_factory_{this};
};

}  // namespace

void ShowLumenSettingsWindow() {
  if (!ash::Shell::HasInstance()) {
    return;
  }
  if (g_settings_window) {
    if (g_settings_window->IsOpen()) {
      g_settings_window->Show();
      return;
    }
    // The window was closed; drop the stale instance before making a new one.
    LumenSettingsWindow* stale = g_settings_window;
    g_settings_window = nullptr;
    delete stale;
  }
  g_settings_window = new LumenSettingsWindow();
  g_settings_window->Show();
}

void CloseLumenSettingsWindow() {
  LumenSettingsWindow* window = g_settings_window;
  g_settings_window = nullptr;
  delete window;
}

}  // namespace kibaos
