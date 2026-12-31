// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/lumen_settings_window.h"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "ash/public/cpp/shell_window_ids.h"
#include "ash/public/cpp/style/color_mode_observer.h"
#include "ash/shell.h"
#include "ash/style/dark_light_mode_controller_impl.h"
#include "ash/system/night_light/night_light_controller_impl.h"
#include "ash/wm/desks/desks_util.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "chromeos/ash/components/audio/cras_audio_handler.h"
#include "chromeos/ash/components/network/network_handler.h"
#include "chromeos/ash/components/network/network_state.h"
#include "chromeos/ash/components/network/network_state_handler.h"
#include "chromeos/ash/components/network/network_state_handler_observer.h"
#include "lumen/settings/about_page.h"
#include "lumen/settings/appearance_page.h"
#include "lumen/settings/display_page.h"
#include "lumen/settings/network_page.h"
#include "lumen/settings/notifications_page.h"
#include "lumen/settings/settings_common.h"
#include "lumen/settings/settings_page.h"
#include "lumen/settings/sound_page.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/aura/kibaos_window_effects.h"
#include "ui/aura/window.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/display/manager/display_manager.h"
#include "ui/display/manager/display_manager_observer.h"
#include "ui/events/event.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/geometry/vector2d.h"
#include "ui/message_center/message_center.h"
#include "ui/message_center/message_center_observer.h"
#include "ui/views/background.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/controls/textfield/textfield_controller.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/layout/box_layout_view.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"
#include "ui/views/widget/widget_delegate.h"

namespace kibaos {

namespace {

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
    SetBetweenChildSpacing(settings::kRowSpacing);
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

// Returns true when |query| matches the page title, subtitle or keywords.
bool PageMatches(const settings::SettingsPage& page, const std::u16string& query) {
  if (query.empty()) {
    return true;
  }
  const std::u16string title = base::ToLowerASCII(page.Title());
  if (title.find(query) != std::u16string::npos) {
    return true;
  }
  const std::u16string subtitle = base::ToLowerASCII(page.Subtitle());
  if (!subtitle.empty() && subtitle.find(query) != std::u16string::npos) {
    return true;
  }
  for (const std::u16string& word : page.Keywords()) {
    if (base::ToLowerASCII(word).find(query) != std::u16string::npos) {
      return true;
    }
  }
  return false;
}

// The single Settings window. It is created on demand and deleted when the
// user closes the window or when CloseLumenSettingsWindow() is called.
class LumenSettingsWindow : public views::WidgetDelegate,
                            public views::TextfieldController,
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
    ShowPage(0);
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
        screen = gfx::Rect(settings::kWindowWidth, settings::kWindowHeight);
      }
      const int width = std::min(settings::kWindowWidth,
                                 std::max(360, screen.width() - 48));
      const int height = std::min(settings::kWindowHeight,
                                  std::max(300, screen.height() - 96));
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

  // views::TextfieldController:
  void ContentsChanged(views::Textfield* sender,
                       const std::u16string& new_contents) override {
    UpdateSearch(new_contents);
  }

  // ash::ColorModeObserver:
  void OnColorModeChanged(bool dark_mode_enabled) override {
    appearance_page_->Refresh();
  }

  // message_center::MessageCenterObserver:
  void OnQuietModeChanged(bool in_quiet_mode) override {
    notifications_page_->Refresh();
  }

  // ash::NetworkStateHandlerObserver:
  void NetworkListChanged() override { network_page_->Refresh(); }
  void DeviceListChanged() override { network_page_->Refresh(); }
  void DefaultNetworkChanged(const ash::NetworkState* /*network*/) override {
    network_page_->Refresh();
  }
  void NetworkConnectionStateChanged(
      const ash::NetworkState* /*network*/) override {
    network_page_->Refresh();
  }
  void OnShuttingDown() override {
    observing_network_ = false;
    network_state_handler_ = nullptr;
  }

  // ash::CrasAudioHandler::AudioObserver:
  void OnOutputNodeVolumeChanged(uint64_t /*node_id*/,
                                 int /*volume*/) override {
    sound_page_->Refresh();
  }
  void OnOutputMuteChanged(bool /*mute_on*/) override {
    sound_page_->Refresh();
  }
  void OnAudioNodesChanged() override { sound_page_->Refresh(); }
  void OnActiveOutputNodeChanged() override { sound_page_->Refresh(); }

  // ash::NightLightController::Observer:
  void OnNightLightEnabledChanged(bool enabled) override {
    display_page_->Refresh();
  }

  // display::DisplayManagerObserver:
  void OnDisplaysInitialized() override { display_page_->Refresh(); }
  void OnDidProcessDisplayChanges(
      const display::DisplayManagerObserver::DisplayConfigurationChange&
          /*configuration_change*/) override {
    display_page_->Refresh();
  }
  void OnDidApplyDisplayChanges() override { display_page_->Refresh(); }

 private:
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
    // and paints its own opaque rounded panel.
    views::Widget::InitParams params(
        views::Widget::InitParams::CLIENT_OWNS_WIDGET,
        views::Widget::InitParams::TYPE_WINDOW_FRAMELESS);
    params.delegate = this;
    params.name = "KibaoSettings";
    params.bounds = gfx::Rect(0, 0, settings::kWindowWidth,
                              settings::kWindowHeight);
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
      style.corner_radius = settings::kWindowRadius;
      style.backdrop_blur_sigma = 0.0f;
      style.surface_alpha = 1.0f;
      aura::kibaos::ApplySurfaceStyle(widget_->GetNativeWindow(), style);
    }
  }

  void AddPage(std::unique_ptr<settings::SettingsPage> page) {
    auto* page_view =
        page_container_->AddChildView(std::make_unique<views::BoxLayoutView>());
    page_view->SetOrientation(views::BoxLayout::Orientation::kVertical);
    page_view->SetBetweenChildSpacing(settings::kCardSpacing);
    page_view->SetCrossAxisAlignment(views::LayoutAlignment::kStretch);
    page_view->SetVisible(false);
    page->Build(page_view);
    pages_.push_back(std::move(page));
    page_views_.push_back(page_view);
  }

  views::LabelButton* AddNavButton(views::BoxLayoutView* parent,
                                   size_t page_index) {
    const bool dark = settings::IsDarkMode();
    auto* button = parent->AddChildView(std::make_unique<views::LabelButton>(
        base::BindRepeating(&LumenSettingsWindow::ShowPage,
                            weak_factory_.GetWeakPtr(), page_index),
        pages_[page_index]->Title()));
    button->SetEnabledTextColors(settings::TextColor(dark));
    button->SetHorizontalAlignment(gfx::ALIGN_LEFT);
    button->SetMinSize(gfx::Size(settings::kSidebarWidth, 36));
    return button;
  }

  void BuildUi() {
    const bool dark = settings::IsDarkMode();
    auto* root = new views::BoxLayoutView();
    contents_ = root;
    root->SetOrientation(views::BoxLayout::Orientation::kVertical);
    root->SetInsideBorderInsets(gfx::Insets(settings::kOuterPadding));
    root->SetBetweenChildSpacing(settings::kColumnSpacing);
    root->SetCrossAxisAlignment(views::LayoutAlignment::kStretch);
    root->SetBackground(views::CreateRoundedRectBackground(
        settings::SurfaceColor(dark), settings::kWindowRadius));

    auto* header_row = root->AddChildView(std::make_unique<SettingsTitleBar>());

    auto* heading =
        header_row->AddChildView(std::make_unique<views::Label>(u"Settings"));
    heading->SetFontList(gfx::FontList().DeriveWithSizeDelta(10));
    heading->SetEnabledColor(settings::TextColor(dark));
    heading->SetAutoColorReadabilityEnabled(false);
    header_row->SetFlexForView(heading, 1);

    auto* close_button =
        header_row->AddChildView(std::make_unique<views::LabelButton>(
            base::BindRepeating(&LumenSettingsWindow::OnClosePressed,
                                weak_factory_.GetWeakPtr()),
            u"Close"));
    close_button->SetEnabledTextColors(settings::TextColor(dark));
    close_button->SetBackground(views::CreateRoundedRectBackground(
        settings::ControlOffColor(dark), 12));
    close_button->SetMinSize(gfx::Size(72, 32));
    close_button->SetAccessibleName(u"Close Settings");

    auto* body = root->AddChildView(std::make_unique<views::BoxLayoutView>());
    root->SetFlexForView(body, 1);
    body->SetOrientation(views::BoxLayout::Orientation::kHorizontal);
    body->SetBetweenChildSpacing(settings::kColumnSpacing);
    body->SetCrossAxisAlignment(views::LayoutAlignment::kStretch);

    // Sidebar: search box, page list, then the Advanced group.
    auto* sidebar = body->AddChildView(std::make_unique<views::BoxLayoutView>());
    sidebar->SetPreferredSize(
        gfx::Size(settings::kSidebarWidth, 0));
    sidebar->SetOrientation(views::BoxLayout::Orientation::kVertical);
    sidebar->SetBetweenChildSpacing(settings::kRowSpacing);
    sidebar->SetCrossAxisAlignment(views::LayoutAlignment::kStretch);

    search_field_ =
        sidebar->AddChildView(std::make_unique<views::Textfield>());
    search_field_->SetPlaceholderText(u"Search settings");
    search_field_->SetAccessibleName(u"Search settings");
    search_field_->SetController(this);

    auto* nav = sidebar->AddChildView(std::make_unique<views::BoxLayoutView>());
    nav->SetOrientation(views::BoxLayout::Orientation::kVertical);
    nav->SetBetweenChildSpacing(settings::kCardSpacing);
    nav->SetCrossAxisAlignment(views::LayoutAlignment::kStretch);

    page_container_ =
        body->AddChildView(std::make_unique<views::BoxLayoutView>());
    body->SetFlexForView(page_container_, 1);
    page_container_->SetOrientation(views::BoxLayout::Orientation::kVertical);
    page_container_->SetBetweenChildSpacing(settings::kCardSpacing);
    page_container_->SetCrossAxisAlignment(views::LayoutAlignment::kStretch);

    // Each page gets its own nav button; advanced pages go under "Advanced".
    AddPage(std::make_unique<settings::AppearancePage>());
    appearance_page_ =
        static_cast<settings::AppearancePage*>(pages_.back().get());
    AddPage(std::make_unique<settings::NotificationsPage>());
    notifications_page_ =
        static_cast<settings::NotificationsPage*>(pages_.back().get());
    AddPage(std::make_unique<settings::NetworkPage>());
    network_page_ = static_cast<settings::NetworkPage*>(pages_.back().get());
    AddPage(std::make_unique<settings::SoundPage>());
    sound_page_ = static_cast<settings::SoundPage*>(pages_.back().get());
    AddPage(std::make_unique<settings::DisplayPage>());
    display_page_ = static_cast<settings::DisplayPage*>(pages_.back().get());
    AddPage(std::make_unique<settings::AboutPage>());
    about_page_ = static_cast<settings::AboutPage*>(pages_.back().get());

    nav_buttons_.assign(pages_.size(), nullptr);
    for (size_t i = 0; i < pages_.size(); ++i) {
      if (!pages_[i]->IsAdvanced()) {
        nav_buttons_[i] = AddNavButton(nav, i);
      }
    }
    if (pages_.empty()) {
      return;
    }
    bool any_advanced = false;
    for (const auto& page : pages_) {
      any_advanced = any_advanced || page->IsAdvanced();
    }
    if (any_advanced) {
      advanced_heading_ =
          nav->AddChildView(std::make_unique<views::Label>(u"Advanced"));
      advanced_heading_->SetFontList(gfx::FontList().DeriveWithSizeDelta(-1));
      advanced_heading_->SetEnabledColor(settings::MutedTextColor(dark));
      advanced_heading_->SetAutoColorReadabilityEnabled(false);
      for (size_t i = 0; i < pages_.size(); ++i) {
        if (pages_[i]->IsAdvanced()) {
          nav_buttons_[i] = AddNavButton(nav, i);
        }
      }
    }
  }

  void UpdateSearch(const std::u16string& query) {
    const std::u16string lowered = base::ToLowerASCII(query);
    for (size_t i = 0; i < pages_.size(); ++i) {
      if (nav_buttons_[i]) {
        nav_buttons_[i]->SetVisible(PageMatches(*pages_[i], lowered));
      }
    }
  }

  void ShowPage(size_t index) {
    if (index >= pages_.size()) {
      return;
    }
    current_page_ = index;
    const bool dark = settings::IsDarkMode();
    for (size_t i = 0; i < page_views_.size(); ++i) {
      page_views_[i]->SetVisible(i == index);
      if (nav_buttons_[i]) {
        const bool selected = i == index;
        nav_buttons_[i]->SetBackground(selected
            ? views::CreateRoundedRectBackground(
                  SkColorSetA(settings::kAccentColor, dark ? 0x40 : 0x24),
                  settings::kCardRadius)
            : nullptr);
        nav_buttons_[i]->SetEnabledTextColors(
            selected ? settings::kAccentColor : settings::TextColor(dark));
      }
    }
    pages_[index]->Refresh();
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
    appearance_page_->Refresh();
    notifications_page_->Refresh();
    network_page_->Refresh();
    sound_page_->Refresh();
    display_page_->Refresh();
  }

  void OnClosePressed() {
    if (widget_) {
      widget_->Close();
    }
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
  raw_ptr<views::Textfield> search_field_ = nullptr;
  raw_ptr<views::BoxLayoutView> page_container_ = nullptr;
  raw_ptr<views::Label> advanced_heading_ = nullptr;
  std::unique_ptr<views::Widget> widget_;
  std::vector<std::unique_ptr<settings::SettingsPage>> pages_;
  std::vector<views::BoxLayoutView*> page_views_;
  std::vector<raw_ptr<views::LabelButton>> nav_buttons_;
  size_t current_page_ = 0;

  raw_ptr<settings::AppearancePage> appearance_page_ = nullptr;
  raw_ptr<settings::NotificationsPage> notifications_page_ = nullptr;
  raw_ptr<settings::NetworkPage> network_page_ = nullptr;
  raw_ptr<settings::SoundPage> sound_page_ = nullptr;
  raw_ptr<settings::DisplayPage> display_page_ = nullptr;
  raw_ptr<settings::AboutPage> about_page_ = nullptr;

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
