// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/ash_shell_init.h"

#include <stdint.h>

#include <algorithm>
#include <cmath>
#include <csignal>
#include <memory>
#include <optional>
#include <stdlib.h>
#include <string>
#include <utility>
#include <vector>

#include "ash/app_list/app_list_controller_impl.h"
#include "ash/app_list/model/app_list_model.h"
#include "ash/app_list/model/search/search_model.h"
#include "ash/app_list/quick_app_access_model.h"
#include "ash/constants/ash_switches.h"
#include "ash/public/cpp/app_list/app_list_types.h"
#include "ash/login/login_screen_controller.h"
#include "ash/public/cpp/holding_space/holding_space_controller.h"
#include "ash/public/cpp/holding_space/holding_space_model.h"
#include "ash/session/session_controller_impl.h"
#include "ash/shell.h"
#include "ash/shell_init_params.h"
#include "ash/system/kibaos/kiba_app_launcher.h"
#include "ash/system/kibaos/kiba_remote_windows.h"
#include "ash/system/model/system_tray_model.h"
#include "ash/wallpaper/wallpaper_controller_impl.h"
#include "ash/wm/desks/desks_util.h"
#include "base/base_paths.h"
#include "base/check.h"
#include "base/command_line.h"
#include "base/files/file_descriptor_watcher_posix.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/logging.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/message_loop/message_pump_type.h"
#include "base/observer_list.h"
#include "base/path_service.h"
#include "base/run_loop.h"
#include "base/threading/thread.h"
#include "base/time/time.h"
#include "chromeos/ash/components/audio/audio_devices_pref_handler_impl.h"
#include "chromeos/ash/components/audio/cras_audio_handler.h"
#include "chromeos/ash/components/dbus/audio/cras_audio_client.h"
#include "chromeos/ash/components/dbus/dlcservice/dlcservice_client.h"
#include "chromeos/ash/components/dbus/hermes/hermes_euicc_client.h"
#include "chromeos/ash/components/dbus/hermes/hermes_manager_client.h"
#include "chromeos/ash/components/dbus/hermes/hermes_profile_client.h"
#include "chromeos/ash/components/dbus/human_presence/human_presence_dbus_client.h"
#include "chromeos/ash/components/dbus/session_manager/session_manager_client.h"
#include "chromeos/ash/components/dbus/shill/shill_clients.h"
#include "chromeos/ash/components/dbus/system_clock/system_clock_client.h"
#include "chromeos/ash/components/dbus/typecd/typecd_client.h"
#include "chromeos/ash/components/dbus/update_engine/update_engine_client.h"
#include "chromeos/ash/components/dbus/userdataauth/userdataauth_client.h"
#include "chromeos/ash/components/geolocation/system_location_provider.h"
#include "chromeos/ash/components/login/login_state/login_state.h"
#include "chromeos/ash/components/network/network_handler.h"
#include "chromeos/ash/components/system/statistics_provider.h"
#include "chromeos/ash/services/bluetooth_config/in_process_instance.h"
#include "chromeos/dbus/power/fake_power_manager_client.h"
#include "chromeos/dbus/power/power_manager_client.h"
#include "chromeos/dbus/power/power_policy_controller.h"
#include "components/account_id/account_id.h"
#include "components/prefs/pref_service.h"
#include "dbus/bus.h"
#include "device/bluetooth/bluetooth_adapter_factory.h"
#include "device/bluetooth/dbus/bluez_dbus_manager.h"
#include "device/bluetooth/floss/floss_dbus_manager.h"
#include "device/bluetooth/floss/floss_features.h"
#include "lumen/kibaos_assistant.h"
#include "lumen/kibaos_prefs.h"
#include "lumen/kibaos_shell_glue.h"
#include "lumen/kibaos_widgets.h"
#include "lumen/lumen_app_list_client.h"
#include "lumen/lumen_ax_platform.h"
#include "lumen/lumen_context_factory.h"
#include "lumen/lumen_data_decoder_provider.h"
#include "lumen/lumen_holding_space_client.h"
#include "lumen/lumen_input_method_manager.h"
#include "lumen/lumen_login_screen_client.h"
#include "lumen/lumen_location_provider.h"
#include "lumen/lumen_new_window_delegate.h"
#include "lumen/lumen_system_tray_client.h"
#include "lumen/wayland/lde_wayland_server.h"
#include "lumen/wayland/lde_wayland_windows.h"
#include "lumen/lumen_keyboard_ui_factory.h"
#include "lumen/lumen_settings_window.h"
#include "lumen/lumen_shell_delegate.h"
#include "lumen/lumen_session_controller_client.h"
#include "lumen/lumen_views_delegate.h"
#include "lumen/lumen_wallpaper_controller_client.h"
#include "mojo/public/cpp/bindings/pending_remote.h"
#include "third_party/cros_system_api/dbus/audio/dbus-constants.h"
#include "third_party/cros_system_api/dbus/login_manager/dbus-constants.h"
#include "third_party/cros_system_api/dbus/shill/dbus-constants.h"
#include "ui/aura/env.h"
#include "ui/aura/screen_ozone.h"
#include "ui/aura/window.h"
#include "ui/base/ime/ash/input_method_manager.h"
#include "ui/base/ime/init/input_method_initializer.h"
#include "ui/display/display.h"
#include "ui/display/manager/display_manager.h"
#include "ui/display/manager/managed_display_info.h"
#include "ui/display/screen.h"
#include "ui/display/types/display_configuration_params.h"
#include "ui/display/types/display_constants.h"
#include "ui/display/types/display_mode.h"
#include "ui/display/types/display_snapshot.h"
#include "ui/display/types/native_display_delegate.h"
#include "ui/display/types/native_display_observer.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gl/gpu_preference.h"
#include "ui/gl/init/gl_factory.h"
#include "ui/ozone/public/ozone_platform.h"
#include "ui/wm/core/wm_state.h"

namespace kibaos {

namespace {

// Set from the signal handler, polled on the UI thread. A signal handler may
// only touch volatile sig_atomic_t state.
volatile std::sig_atomic_t g_shutdown_signal = 0;

void OnShutdownSignal(int signal_number) {
  g_shutdown_signal = signal_number;
}

// How often the UI thread checks whether a termination signal arrived. The
// session manager stops the UI with SIGTERM, so shutdown latency matters more
// than the (negligible) cost of two wakeups per second.
constexpr base::TimeDelta kShutdownPollInterval = base::Milliseconds(250);

// LDE as a Wayland server. With this switch the session publishes a Wayland
// socket and shows every client toplevel as a window of its own, which is the
// compositor role of a desktop. The next app that starts with
// WAYLAND_DISPLAY=<socket name> (the server logs it) is then an LDE client.
constexpr char kLdeWaylandServerSwitch[] = "lde-wayland-server";
// The socket name to ask for. Empty asks libwayland for the next free name
// (wayland-0, wayland-1, ...).
constexpr char kLdeWaylandSocketSwitch[] = "lde-wayland-socket";
// LDE owns the display: the Wayland server opens a DRM/KMS output and reads
// seat input, and LDE's own UI is its first client, so no Weston or other
// compositor is needed.
constexpr char kLdeDrmSwitch[] = "lde-drm";
// DRM device node to use with --lde-drm. Empty tries /dev/dri/card0, card1, ...
constexpr char kLdeDrmDeviceSwitch[] = "lde-drm-device";

// Connects to the system D-Bus, or returns null when no bus answers.
//
// The chromeos platform clients talk to system services (powerd, Hammerd,
// typecd), so they need the system bus. A machine without one (a plain
// desktop, a test VM) gets the fake clients instead, which is the only state
// Ash can start in there. Connect() is a blocking socket connect to the local
// daemon, so it returns a result before the shell exists.
scoped_refptr<dbus::Bus> ConnectSystemBus() {
  dbus::Bus::Options options;
  options.bus_type = dbus::Bus::SYSTEM;
  // Bus takes Options by value, and Options is move-only, so pass it as an
  // rvalue.
  scoped_refptr<dbus::Bus> bus =
      base::MakeRefCounted<dbus::Bus>(std::move(options));
  if (!bus->Connect()) {
    LOG(WARNING) << "The system D-Bus is not reachable; the platform clients "
                    "run as fakes.";
    return nullptr;
  }
  LOG(INFO) << "Connected to the system D-Bus.";
  return bus;
}

// True when a process owns |service_name| on the bus.
//
// A plain desktop has a system bus, so the connect above succeeds there, but
// none of the ChromeOS services answer on it. The real clients would then sit
// without data for ever, so each of them is created only when its own service
// has an owner, and the fake client stands in when it does not.
bool HasService(dbus::Bus* bus, const char* service_name) {
  if (!bus) {
    return false;
  }
  // BLOCKING CALL, but only for one name-owner query to the local daemon.
  // SUPPRESS_ERRORS keeps a missing name out of the log as an error.
  return !bus->GetServiceOwnerAndBlock(service_name,
                                       dbus::Bus::SUPPRESS_ERRORS)
              .empty();
}

// The scale, pixel size, native origin and refresh rate of a display as
// Ozone's display::Screen reports it. They feed both the display delegate and
// the Ash DisplayManager sync below.
float DisplayScale(const display::Display& display) {
  // A good default for a non-technical user is 100%: readable and predictable.
  // Ozone's display::Screen supplies the scale LDE should show; a missing,
  // zero, negative or non-finite value falls back to 100% instead of producing
  // a zero-sized or infinite layout.
  const float scale = display.device_scale_factor();
  return std::isfinite(scale) && scale > 0.0f ? scale : 1.0f;
}

gfx::Size DisplayPixelSize(const display::Display& display) {
  const gfx::Size size = display.GetSizeInPixel();
  if (!size.IsEmpty()) {
    return size;
  }
  const float scale = DisplayScale(display);
  // Clamp to at least one pixel so a very small reported scale can never turn
  // a real display into a zero-sized one that Ash then drops.
  return gfx::Size(
      std::max(
          1, static_cast<int>(std::lround(display.bounds().width() * scale))),
      std::max(
          1, static_cast<int>(std::lround(display.bounds().height() * scale))));
}

gfx::Point DisplayNativeOrigin(const display::Display& display) {
  const float scale = DisplayScale(display);
  return gfx::Point(
      static_cast<int>(std::lround(display.bounds().x() * scale)),
      static_cast<int>(std::lround(display.bounds().y() * scale)));
}

float DisplayRefreshRate(const display::Display& display) {
  const float refresh = display.display_frequency();
  return refresh > 0.0f ? refresh : 60.0f;
}

// A display::NativeDisplayDelegate for Ozone platforms that have no display
// control of their own. Ozone Wayland (and X11) return null from
// ui::OzonePlatform::CreateNativeDisplayDelegate(), but Ash's
// DisplayConfigurator dereferences its delegate when it initializes, so a
// self-hosted Wayland session needs one. It reports the displays that Ozone's
// display::Screen already exposes (one per wl_output) and accepts their
// configuration unchanged: the Wayland compositor owns the outputs.
class LumenNativeDisplayDelegate : public display::NativeDisplayDelegate {
 public:
  LumenNativeDisplayDelegate() = default;
  ~LumenNativeDisplayDelegate() override = default;

  LumenNativeDisplayDelegate(const LumenNativeDisplayDelegate&) = delete;
  LumenNativeDisplayDelegate& operator=(const LumenNativeDisplayDelegate&) =
      delete;

  // display::NativeDisplayDelegate:
  void Initialize() override {}
  void TakeDisplayControl(display::DisplayControlCallback callback) override {
    std::move(callback).Run(true);
  }
  void RelinquishDisplayControl(
      display::DisplayControlCallback callback) override {
    std::move(callback).Run(true);
  }
  void GetDisplays(display::GetDisplaysCallback callback) override {
    EnsureSnapshots();
    std::vector<raw_ptr<display::DisplaySnapshot, DanglingUntriaged>> displays;
    displays.reserve(snapshots_.size());
    for (auto& snapshot : snapshots_) {
      displays.push_back(snapshot.get());
    }
    std::move(callback).Run(displays);
  }
  void Configure(
      const std::vector<display::DisplayConfigurationParams>& requests,
      display::ConfigureCallback callback,
      display::ModesetFlags) override {
    // Ozone has already applied the mode and layout it reported. Echo the
    // requests back and report success so the configurator can finish its
    // commit pass and update its snapshots.
    std::move(callback).Run(requests, true);
  }
  void SetHdcpKeyProp(int64_t,
                      const std::string&,
                      display::SetHdcpKeyPropCallback callback) override {
    std::move(callback).Run(false);
  }
  void GetHDCPState(const display::DisplaySnapshot&,
                    display::GetHDCPStateCallback callback) override {
    std::move(callback).Run(false, display::HDCP_STATE_UNDESIRED,
                           display::CONTENT_PROTECTION_METHOD_NONE);
  }
  void SetHDCPState(const display::DisplaySnapshot&,
                    display::HDCPState,
                    display::ContentProtectionMethod,
                    display::SetHDCPStateCallback callback) override {
    std::move(callback).Run(false);
  }
  void SetColorTemperatureAdjustment(
      int64_t,
      const display::ColorTemperatureAdjustment&) override {}
  void SetColorCalibration(int64_t,
                           const display::ColorCalibration&) override {}
  void SetGammaAdjustment(int64_t,
                          const display::GammaAdjustment&) override {}
  void SetPrivacyScreen(int64_t,
                        bool,
                        display::SetPrivacyScreenCallback callback) override {
    std::move(callback).Run(false);
  }
  void GetSeamlessRefreshRates(
      int64_t,
      display::GetSeamlessRefreshRatesCallback callback) const override {
    std::move(callback).Run(std::nullopt);
  }
  void AddObserver(display::NativeDisplayObserver* observer) override {
    observers_.AddObserver(observer);
  }
  void RemoveObserver(display::NativeDisplayObserver* observer) override {
    observers_.RemoveObserver(observer);
  }
  display::FakeDisplayController* GetFakeDisplayController() override {
    return nullptr;
  }

 private:
  void EnsureSnapshots() {
    if (snapshots_built_) {
      return;
    }
    snapshots_built_ = true;
    display::Screen* screen = display::Screen::Get();
    if (!screen) {
      return;
    }
    for (const display::Display& display : screen->GetAllDisplays()) {
      if (!display.is_valid() || display.bounds().IsEmpty()) {
        continue;
      }
      const gfx::Size pixel_size = DisplayPixelSize(display);
      if (pixel_size.IsEmpty()) {
        continue;
      }
      const float refresh = DisplayRefreshRate(display);
      display::DisplaySnapshot::DisplayModeList modes;
      modes.push_back(std::make_unique<display::DisplayMode>(
          pixel_size, /*interlaced=*/false, refresh));
      const display::DisplayMode* mode = modes.back().get();
      const std::string name =
          display.label().empty() ? std::string("LDE display")
                                  : display.label();
      auto snapshot = std::make_unique<display::DisplaySnapshot>(
          display.id(), display.id(), display::kInvalidDisplayId,
          /*connector_index=*/0, DisplayNativeOrigin(display),
          /*physical_size=*/gfx::Size(),
          display::DISPLAY_CONNECTION_TYPE_UNKNOWN, /*base_connector_id=*/0,
          std::vector<uint64_t>(), /*is_aspect_preserving_scaling=*/false,
          /*has_overscan=*/false, display::kNotSupported,
          /*has_content_protection_key=*/false,
          display::DisplaySnapshot::ColorInfo(), name, base::FilePath(),
          std::move(modes), display::PanelOrientation::kNormal,
          std::vector<uint8_t>(), mode, mode,
          display::DisplaySnapshot::kInvalidProductCode,
          display::kInvalidYearOfManufacture, gfx::Size(64, 64),
          display::VariableRefreshRateState::kVrrNotCapable,
          display::DrmFormatsAndModifiers());
      snapshots_.push_back(std::move(snapshot));
    }
  }

  std::vector<std::unique_ptr<display::DisplaySnapshot>> snapshots_;
  bool snapshots_built_ = false;
  base::ObserverList<display::NativeDisplayObserver>::Unchecked observers_;
};

// Ash's DisplayManager learns about displays from its native display delegate
// or --ash-host-window-bounds. On Ozone Wayland the authoritative list is the
// Wayland screen that Ozone installed as display::Screen. When the two differ
// (for example when the build does not identify itself as ChromeOS and Ash
// falls back to its default display), tell the DisplayManager about the real
// outputs so its root windows match what the compositor shows.
void SyncAshDisplaysFromOzone() {
  display::DisplayManager* display_manager = nullptr;
  if (ash::Shell::HasInstance()) {
    display_manager = ash::Shell::Get()->display_manager();
  }
  display::Screen* screen = display::Screen::Get();
  if (!display_manager || !screen) {
    return;
  }
  const std::vector<display::Display>& screen_displays =
      screen->GetAllDisplays();
  if (screen_displays.empty()) {
    return;
  }

  bool in_sync =
      display_manager->active_display_list().size() == screen_displays.size();
  if (in_sync) {
    for (const display::Display& display : screen_displays) {
      const display::Display* active = nullptr;
      for (const display::Display& candidate :
           display_manager->active_display_list()) {
        if (candidate.id() == display.id()) {
          active = &candidate;
          break;
        }
      }
      if (!active || active->bounds() != display.bounds() ||
          std::abs(active->device_scale_factor() -
                   display.device_scale_factor()) >= 0.01f) {
        in_sync = false;
        break;
      }
    }
  }
  if (in_sync) {
    return;
  }

  std::vector<display::ManagedDisplayInfo> infos;
  infos.reserve(screen_displays.size());
  for (const display::Display& display : screen_displays) {
    if (!display.is_valid() || display.bounds().IsEmpty()) {
      continue;
    }
    const gfx::Size pixel_size = DisplayPixelSize(display);
    if (pixel_size.IsEmpty()) {
      continue;
    }
    const float scale = DisplayScale(display);
    const float refresh = DisplayRefreshRate(display);
    display::ManagedDisplayInfo info(
        display.id(),
        display.label().empty() ? std::string("LDE display") : display.label(),
        /*has_overscan=*/false);
    info.set_port_display_id(display.id());
    info.set_edid_display_id(display::kInvalidDisplayId);
    info.set_native(true);
    info.set_from_native_platform(true);
    info.set_detected(true);
    info.set_device_scale_factor(scale);
    info.set_refresh_rate(refresh);
    info.SetBounds(gfx::Rect(DisplayNativeOrigin(display), pixel_size));
    display::ManagedDisplayInfo::ManagedDisplayModeList modes;
    modes.emplace_back(pixel_size, refresh, /*is_interlaced=*/false,
                       /*native=*/true, scale);
    info.SetManagedDisplayModes(modes);
    infos.push_back(std::move(info));
  }
  if (infos.empty()) {
    return;
  }
  LOG(INFO) << "Syncing Ash's display list with Ozone's " << infos.size()
            << " display(s).";
  display_manager->OnNativeDisplaysChanged(infos);
}

// Uses the KibaOS wallpaper shipped next to the binary when the session did not
// pass one with --default-wallpaper-large. WallpaperController reads the switch
// when Ash creates the first user's wallpaper, so it has to be set before the
// shell starts.
void UseBundledWallpaperIfUnset() {
  base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();
  if (!command_line->GetSwitchValuePath(ash::switches::kDefaultWallpaperLarge)
           .empty()) {
    return;
  }

  std::vector<base::FilePath> candidates;
  base::FilePath assets;
  if (base::PathService::Get(base::DIR_ASSETS, &assets)) {
    candidates.push_back(assets.AppendASCII("default-wallpaper.png"));
  }
  candidates.push_back(
      base::FilePath("/usr/share/kibaos/default-wallpaper.png"));
  for (const base::FilePath& candidate : candidates) {
    if (base::PathExists(candidate)) {
      command_line->AppendSwitchPath(ash::switches::kDefaultWallpaperLarge,
                                     candidate);
      LOG(INFO) << "Using KibaOS wallpaper " << candidate.value();
      return;
    }
  }
}

}  // namespace

AshShellInit::AshShellInit() = default;

AshShellInit::~AshShellInit() {
  Shutdown();
}

bool AshShellInit::InitPlatform() {
  auto* command_line = base::CommandLine::ForCurrentProcess();
  UseBundledWallpaperIfUnset();

  auto* statistics_provider = ash::system::StatisticsProvider::GetInstance();
  if (statistics_provider->GetLoadingState() ==
      ash::system::StatisticsProvider::LoadingState::kNotStarted) {
    statistics_provider->StartLoadingMachineStatistics(
        /*load_oem_manifest=*/false);
    statistics_provider_loading_started_ = true;
  }

  if (!ash::LoginState::IsInitialized()) {
    ash::LoginState::Initialize();
  }

  if (!ash::SystemLocationProvider::IsInitialized()) {
    ash::SystemLocationProvider::Initialize(
        std::make_unique<LumenLocationProvider>());
    system_location_provider_initialised_ = true;
  }

  main_fd_watcher_io_thread_ = std::make_unique<base::Thread>("LdeFdWatch");
  if (!main_fd_watcher_io_thread_->StartWithOptions(
          base::Thread::Options(base::MessagePumpType::IO, 0))) {
    LOG(ERROR) << "Failed to start the LDE fd-watch IO thread.";
    main_fd_watcher_io_thread_.reset();
    return false;
  }
  main_fd_watcher_ = std::make_unique<base::FileDescriptorWatcher>(
      main_fd_watcher_io_thread_->task_runner());

  // With --lde-drm LDE owns the machine: start the DRM/KMS output and seat
  // input before Ozone, then let Ozone's Wayland platform connect to LDE's own
  // socket as its first client. No Weston is involved.
  if (command_line->HasSwitch(kLdeDrmSwitch) &&
      !StartSelfHostedWaylandServer()) {
    return false;
  }

  // LDE's own surface reaches the server through wl_shm when it uses software
  // GL; the server also imports dmabuf buffers, but the GPU-backed GL path in a
  // self-hosted session is not tried yet. Set the software default before
  // Ozone starts, because Ozone and GL both read these switches. A command line
  // that already chose --use-gl or --use-angle keeps its choice.
  if (owns_display_ && !command_line->HasSwitch("use-gl") &&
      !command_line->HasSwitch("use-angle")) {
    command_line->AppendSwitchASCII("use-gl", "angle");
    command_line->AppendSwitchASCII("use-angle", "swiftshader");
    LOG(INFO) << "Own display: using software GL (ANGLE SwiftShader) for LDE's "
                 "own window, which presents through wl_shm.";
  }

  // Lumen is a single-process UI: Ash, Aura and the in-process compositor all
  // live in this process, so tell Ozone not to expect a separate GPU process.
  ui::OzonePlatform::InitParams ozone_params;
  ozone_params.single_process = true;

  // Ash reads ui::OzonePlatform::GetInstance() unconditionally (input
  // controller, cursor factory, native display delegate, ...), so the platform
  // must be up before ash::Shell::CreateInstance().
  if (!ui::OzonePlatform::InitializeForUI(ozone_params)) {
    LOG(ERROR) << "Ozone failed to initialise the platform for the UI. "
                  "Check --ozone-platform and the display server.";
    return false;
  }

  // With --lde-drm, LDE's own UI must be a client of LDE's own server. Any
  // other platform would draw the desktop somewhere else and leave the DRM
  // output blank, so refuse to start instead.
  if (owns_display_) {
    const std::string platform_name =
        ui::OzonePlatform::GetPlatformNameForTest();
    if (platform_name != "wayland") {
      LOG(ERROR) << "LDE owns the display, but Ozone started the \""
                 << platform_name << "\" platform instead of \"wayland\"; "
                 << "start with --ozone-platform=wayland so LDE's UI is shown "
                 << "on its own display.";
      return false;
    }
  }
  ui::OzonePlatform::InitializeForGPU(ozone_params);

  // The compositor needs a GL implementation before the first ui::Compositor is
  // created. Without it Lumen can still run headless for testing, but it cannot
  // present anything.
  const bool headless = command_line->HasSwitch("lumen-headless");
  if (!gl::init::InitializeGLOneOff(gl::GpuPreference::kDefault)) {
    if (!headless) {
      LOG(ERROR) << "Failed to initialise GL; Lumen cannot present a desktop.";
      return false;
    }
    LOG(WARNING) << "GL initialisation failed; continuing headless.";
  }

  // display::Screen is the Ozone-backed screen. Ash dereferences it while
  // creating the display manager and the cursor manager, so it must exist
  // before the shell.
  screen_ = std::make_unique<aura::ScreenOzone>();

  env_ = aura::Env::CreateInstance();
  if (!env_) {
    LOG(ERROR) << "Failed to create the Aura environment.";
    return false;
  }

  ax_platform_ = std::make_unique<LumenAXPlatform>();

  wm_state_ = std::make_unique<wm::WMState>();

  // Ash creates Views widgets (shelf, system tray, ...) during shell start-up.
  views_delegate_ = std::make_unique<LumenViewsDelegate>();

  // Ash reads local-state prefs throughout start-up; Chrome used to provide
  // this from the browser process.
  local_state_ = CreateLocalState();
  if (!local_state_) {
    LOG(ERROR) << "Failed to create the shell local-state PrefService.";
    return false;
  }
  signin_prefs_ = CreateSigninPrefs();
  user_prefs_ = CreateUserPrefs();
  if (!signin_prefs_ || !user_prefs_) {
    LOG(ERROR) << "Failed to create the session PrefServices.";
    return false;
  }

  // The compositor runs in this process, like the rest of the desktop. Window
  // output is on unless the run is headless: a surface that is never shown
  // renders nothing to the display server.
  context_factory_ =
      std::make_unique<LumenContextFactory>(/*output_to_window=*/!headless);

  // Required by ash::Shell::Init(). LDE's factory makes the keyboard window
  // itself, where Chrome's browser process used to serve it.
  keyboard_ui_factory_ =
      std::make_unique<LumenKeyboardUIFactory>(/*input_method=*/nullptr);

  // The input method thread-local state must exist before Ash creates its IME.
  ui::InitializeInputMethod();
  input_method_initialised_ = true;
  if (!ash::input_method::InputMethodManager::Get()) {
    ash::input_method::InputMethodManager::Initialize(
        new LumenInputMethodManager());
    input_method_manager_initialised_ = true;
  }

  // ash::Shell dereferences the chromeos D-Bus clients while it starts. The
  // first is PowerStatus, whose constructor adds a power observer from
  // ash::Shell's own constructor, and PowerPrefs needs the power policy
  // controller a little later. Chrome's browser process created these clients;
  // Lumen is the embedder now and has to create them itself.
  //
  // The power client is real only when powerd itself answers on the system
  // bus. A bus that connects but has no powerd is a plain desktop, and its
  // real client would never report a battery; the fake one does.
  dbus_bus_ = ConnectSystemBus();
  platform_clients_available_ =
      HasService(dbus_bus_.get(), power_manager::kPowerManagerServiceName);
  if (platform_clients_available_) {
    chromeos::PowerManagerClient::Initialize(dbus_bus_.get());
  } else {
    LOG(INFO) << "No power manager on the system bus; the power client runs "
                 "as a fake.";
    chromeos::PowerManagerClient::InitializeFake();
    // The fake reports no initial screen or keyboard brightness, which makes
    // the brightness controllers fail to save prefs on session activation.
    chromeos::FakePowerManagerClient* fake_power =
        chromeos::FakePowerManagerClient::Get();
    fake_power->set_screen_brightness_percent(80);
    fake_power->set_keyboard_brightness_percent(50);
  }
  chromeos::PowerPolicyController::Initialize(
      chromeos::PowerManagerClient::Get());

  // The audio pair: Ash reads the volume, the mute state and the device list
  // through CrasAudioHandler, which needs CrasAudioClient first. The prefs come
  // from Lumen's local state, whose registry CreateLocalState() fills with the
  // audio device prefs.
  if (HasService(dbus_bus_.get(), cras::kCrasServiceName)) {
    ash::CrasAudioClient::Initialize(dbus_bus_.get());
  } else {
    ash::CrasAudioClient::InitializeFake();
  }
  ash::CrasAudioHandler::Initialize(
      mojo::NullRemote(),
      base::MakeRefCounted<ash::AudioDevicesPrefHandlerImpl>(
          local_state_.get()));

  // The other half of the power pair: the session manager owns the lock screen
  // and the shutdown request.
  if (HasService(dbus_bus_.get(), login_manager::kSessionManagerServiceName)) {
    ash::SessionManagerClient::Initialize(dbus_bus_.get());
  } else {
    ash::SessionManagerClient::InitializeFake();
  }

  if (dbus_bus_) {
    ash::HermesProfileClient::Initialize(dbus_bus_.get());
    ash::HermesEuiccClient::Initialize(dbus_bus_.get());
    ash::HermesManagerClient::Initialize(dbus_bus_.get());
  } else {
    ash::HermesProfileClient::InitializeFake();
    ash::HermesEuiccClient::InitializeFake();
    ash::HermesManagerClient::InitializeFake();
  }

  if (dbus_bus_) {
    ash::TypecdClient::Initialize(dbus_bus_.get());
    ash::SystemClockClient::Initialize(dbus_bus_.get());
    ash::HumanPresenceDBusClient::Initialize(dbus_bus_.get());
    ash::DlcserviceClient::Initialize(dbus_bus_.get());
    ash::UpdateEngineClient::Initialize(dbus_bus_.get());
    ash::UserDataAuthClient::Initialize(dbus_bus_.get());
  } else {
    ash::TypecdClient::InitializeFake();
    ash::SystemClockClient::InitializeFake();
    ash::HumanPresenceDBusClient::InitializeFake();
    ash::DlcserviceClient::InitializeFake();
    ash::UpdateEngineClient::InitializeFake();
    ash::UserDataAuthClient::InitializeFake();
  }

  // The network stack: Ash calls NetworkHandler::Get() as soon as a network
  // view exists, and NetworkHandler is built on the shill clients. The real
  // clients only make sense when shill itself answers on the bus, so a plain
  // desktop gets the fakes and the fake state handler the views can read.
  if (HasService(dbus_bus_.get(), shill::kFlimflamServiceName)) {
    ash::shill_clients::Initialize(dbus_bus_.get());
    ash::NetworkHandler::Initialize();
  } else {
    ash::shill_clients::InitializeFakes();
    ash::NetworkHandler::InitializeFake();
  }
  dbus_clients_initialised_ = true;

  // Bluetooth: device::BluetoothAdapter::CreateAdapter chooses Floss or BlueZ
  // from the same feature, and either backend must have its D-Bus manager up
  // before Shell creates BluetoothStateCache and the Bluetooth config service
  // asks for the adapter. Without a system bus the backend uses its fakes, as
  // the other platform clients do.
  if (floss::features::IsFlossEnabled()) {
    if (dbus_bus_) {
      floss::FlossDBusManager::Initialize(dbus_bus_.get());
    } else {
      floss::FlossDBusManager::InitializeFake();
    }
    bluetooth_backend_ = BluetoothBackend::kFloss;
  } else {
    if (dbus_bus_) {
      bluez::BluezDBusManager::Initialize(dbus_bus_.get());
    } else {
      bluez::BluezDBusManager::InitializeFake();
    }
    bluetooth_backend_ = BluetoothBackend::kBluez;
  }
  ash::bluetooth_config::SetPrefs(/*logged_in_profile_prefs=*/nullptr,
                                  local_state_.get());

  LOG(INFO) << "Platform clients ready.";
  return true;
}

bool AshShellInit::Init(ShellGlue* glue) {
  CHECK(glue);
  CHECK(!initialised_) << "AshShellInit::Init() called more than once";
  CHECK(!glue_) << "AshShellInit::Init() called more than once";

  if (!InitPlatform()) {
    // Roll back the pieces InitPlatform() already started (the self-hosted
    // DRM/KMS server, Ozone, the D-Bus clients, the input method), so a failed
    // start leaves no display server or client behind.
    Shutdown();
    return false;
  }

  glue_ = glue;

  ash::ShellInitParams shell_init_params;
  shell_init_params.delegate = glue_->TakeShellDelegate();
  shell_init_params.context_factory = context_factory_->context_factory();
  shell_init_params.local_state = local_state_.get();
  shell_init_params.keyboard_ui_factory = std::move(keyboard_ui_factory_);
  // Ash creates its own Hammerd and Usbguard clients from this bus. A bus
  // without powerd is not a ChromeOS platform bus, so Ash's clients stay fake
  // there as well, and a null bus is their fake path.
  shell_init_params.dbus_bus =
      platform_clients_available_ ? dbus_bus_ : nullptr;
  // Ash's DisplayConfigurator needs a NativeDisplayDelegate. Ozone DRM
  // supplies the real hardware delegate, but Ozone Wayland (and X11) return
  // null, and DisplayConfigurator dereferences the delegate when Ash starts
  // on a platform that identifies itself as ChromeOS. Pass the platform's own
  // delegate when it has one, otherwise report Ozone's displays through our
  // delegate so the desktop starts and its windows match the Wayland outputs.
  std::unique_ptr<display::NativeDisplayDelegate> native_display_delegate =
      ui::OzonePlatform::GetInstance()->CreateNativeDisplayDelegate();
  if (!native_display_delegate) {
    native_display_delegate = std::make_unique<LumenNativeDisplayDelegate>();
  }
  shell_init_params.native_display_delegate =
      std::move(native_display_delegate);

  // LDE has no browser process to launch the data_decoder service, so Ash's
  // image decoding (including the wallpaper) uses this in-process provider.
  // It must exist before the shell is created and outlive it.
  data_decoder_provider_ = std::make_unique<LumenDataDecoderProvider>();
  // Constructing the NewWindowDelegate registers it as Ash's global embedder
  // delegate; without it, common shortcuts and notifications dereference a
  // null pointer.
  new_window_delegate_ = std::make_unique<LumenNewWindowDelegate>();
  system_tray_client_ = std::make_unique<LumenSystemTrayClient>();
  holding_space_client_ = std::make_unique<LumenHoldingSpaceClient>();
  holding_space_model_ = std::make_unique<ash::HoldingSpaceModel>();
  login_screen_client_ = std::make_unique<LumenLoginScreenClient>();

  LOG(INFO) << "Creating Ash shell...";
  ash::Shell::CreateInstance(std::move(shell_init_params));
  LOG(INFO) << "Ash shell instance created.";
  ash::Shell::Get()->system_tray_model()->SetClient(system_tray_client_.get());

  session_controller_client_ = std::make_unique<LumenSessionControllerClient>(
      ash::Shell::Get()->session_controller(), signin_prefs_.get(),
      user_prefs_.get());
  session_controller_client_->Initialize();
  LOG(INFO) << "LDE session active.";

  // The launcher needs an active app list model and a client that launches
  // the discovered desktop apps. LDE has no browser process to provide them.
  if (ash::AppListControllerImpl* app_list_controller =
          ash::Shell::Get()->app_list_controller()) {
    app_list_model_ = std::make_unique<ash::AppListModel>(nullptr);
    app_list_search_model_ = std::make_unique<ash::SearchModel>();
    quick_app_access_model_ = std::make_unique<ash::QuickAppAccessModel>();
    app_list_client_ = std::make_unique<LumenAppListClient>(
        app_list_model_.get(), app_list_search_model_.get());
    app_list_controller->SetClient(app_list_client_.get());
    app_list_controller->SetActiveModel(
        ash::kAppListProfileIdStartFrom, app_list_model_.get(),
        app_list_search_model_.get(), quick_app_access_model_.get());
    app_list_client_->Start();
  }

  const AccountId active_account_id =
      ash::Shell::Get()->session_controller()->GetActiveAccountId();
  // Ash calls these embedder clients from login/lock and holding-space paths.
  // LDE runs an active local session, so the login client declines auth and
  // holding space gets an empty model owned by this object.
  if (ash::LoginScreenController* login_screen_controller =
          ash::Shell::Get()->login_screen_controller()) {
    login_screen_controller->SetClient(login_screen_client_.get());
  }
  if (ash::HoldingSpaceController* holding_space_controller =
          ash::HoldingSpaceController::Get()) {
    holding_space_controller->RegisterClientAndModelForUser(
        active_account_id, holding_space_client_.get(),
        holding_space_model_.get());
  }

  // LDE has no login flow that sets the wallpaper, so load the bundled default
  // once the user session is active. The wallpaper controller reads the
  // --default-wallpaper-large path set by UseBundledWallpaperIfUnset().
  if (ash::WallpaperControllerImpl* wallpaper_controller =
          ash::Shell::Get()->wallpaper_controller()) {
    // Ash needs an embedder client for wallpaper removal and online
    // wallpapers; LDE has no browser process, so it gets a minimal client that
    // declines online requests and reports no files to remove.
    wallpaper_controller_client_ =
        std::make_unique<LumenWallpaperControllerClient>();
    wallpaper_controller->SetClient(wallpaper_controller_client_.get());
    wallpaper_controller->SetDefaultWallpaper(
        active_account_id, /*show_wallpaper=*/true, base::DoNothing());
  }

  // The Settings tile, desktop menu and launcher open Lumen's native Settings
  // window before falling back to an installed external settings app.
  ash::kibaos::SetKibaSettingsLauncher(base::BindRepeating([]() {
    ShowLumenSettingsWindow();
    return true;
  }));

  // In --lde-drm mode external client windows are compositor surfaces, not
  // Aura windows. Give the dock their list and a way to focus or minimize
  // them. The server posts the list on the UI thread, and dock clicks post
  // commands back to the server thread.
  if (owns_display_ && wayland_server_) {
    ash::kibaos::SetKibaRemoteWindowCommand(base::BindRepeating(
        [](AshShellInit* init, uint32_t surface_id, bool minimize) {
          if (!init->wayland_server_) {
            return;
          }
          if (minimize) {
            init->wayland_server_->MinimizeWindow(surface_id);
          } else {
            init->wayland_server_->FocusWindow(surface_id);
          }
        },
        base::Unretained(this)));
    wayland_server_->SetWindowListCallback(base::BindRepeating(
        [](const std::vector<LdeWaylandServer::WindowInfo>& windows) {
          std::vector<ash::kibaos::KibaRemoteWindow> remote;
          remote.reserve(windows.size());
          for (const LdeWaylandServer::WindowInfo& window : windows) {
            ash::kibaos::KibaRemoteWindow entry;
            entry.id = window.surface_id;
            entry.app_id = window.app_id;
            entry.title = window.title;
            entry.active = window.active;
            entry.minimized = window.minimized;
            entry.stack_order = window.stack_order;
            remote.push_back(std::move(entry));
          }
          ash::kibaos::SetKibaRemoteWindows(std::move(remote));
        }));
  }

  // On Ozone Wayland, Ozone's Wayland screen owns the display list. Make sure
  // Ash's DisplayManager has the same displays before the desktop furniture is
  // placed on the root window.
  if (ui::OzonePlatform::GetPlatformNameForTest() == "wayland") {
    SyncAshDisplaysFromOzone();
  }

  // The desktop widgets are shell furniture like the card: they live in the
  // wallpaper container, so app windows cover them and a desk switch cannot
  // leave them on one desk.
  if (aura::Window* wallpaper_container =
          ash::Shell::GetContainer(ash::Shell::GetPrimaryRootWindow(),
                                   ash::kShellWindowId_WallpaperContainer)) {
    widgets_ = std::make_unique<KibaWidgets>();
    widgets_->Start(wallpaper_container);
  } else {
    LOG(WARNING) << "No wallpaper container; the desktop widgets stay off.";
  }

  // The assistant card is shell UI, so it needs Ash's root window. Starting it
  // also asks org.kibaos.Kiba1 for its state, which is what activates the
  // daemon; a session without a session bus simply gets no card.
  assistant_ = std::make_unique<KibaAssistant>();
  if (!assistant_->Start(ash::Shell::GetPrimaryRootWindow())) {
    assistant_.reset();
  }

  // The Wayland server needs the shell's containers for the windows it shows,
  // so it starts here and not in InitPlatform(). With --lde-drm the server from
  // InitPlatform() already serves other apps on its socket, so the window layer
  // would have the client of a compositor that owns the display: not a role it
  // can play.
  if (!wayland_server_ &&
      base::CommandLine::ForCurrentProcess()->HasSwitch(
          kLdeWaylandServerSwitch)) {
    StartWaylandServer();
  } else if (wayland_server_ && owns_display_ &&
             base::CommandLine::ForCurrentProcess()->HasSwitch(
                 kLdeWaylandServerSwitch)) {
    LOG(INFO) << "--lde-wayland-server is redundant with --lde-drm: LDE's own "
                 "display server already serves other apps on WAYLAND_DISPLAY="
              << wayland_server_->socket_name() << ".";
  }

  initialised_ = true;
  LOG(INFO) << "Ash shell created and initialised.";
  return true;
}

int AshShellInit::Run() {
  CHECK(initialised_) << "AshShellInit::Run() called before Init()";
  CHECK(!run_loop_) << "AshShellInit::Run() called more than once";

  if (quit_requested_) {
    return exit_code_;
  }

  StartShutdownSignalHandling();

  LOG(INFO) << "Running Ash shell message loop.";
  run_loop_ = std::make_unique<base::RunLoop>();
  run_loop_->Run();
  run_loop_.reset();

  StopShutdownSignalHandling();

  LOG(INFO) << "Ash shell message loop exited with code " << exit_code_;
  return exit_code_;
}

void AshShellInit::Quit(int exit_code) {
  exit_code_ = exit_code;
  if (run_loop_) {
    run_loop_->Quit();
  } else {
    quit_requested_ = true;
  }
}

bool AshShellInit::StartSelfHostedWaylandServer() {
  auto* command_line = base::CommandLine::ForCurrentProcess();

  LdeWaylandServer::OutputOptions options;
  options.use_drm = true;
  options.drm_device = command_line->GetSwitchValueASCII(kLdeDrmDeviceSwitch);
  options.forward_input = true;

  // No UI-thread callbacks: the server composes the client surfaces itself and
  // scans them out on the DRM output, and LDE's own desktop is one of those
  // clients through Ozone Wayland.
  wayland_server_ = std::make_unique<LdeWaylandServer>(
      LdeWaylandServer::FrameCallback(), LdeWaylandServer::ClosedCallback());

  const std::string socket_name =
      command_line->GetSwitchValueASCII(kLdeWaylandSocketSwitch);
  if (!wayland_server_->Start(socket_name, gfx::Size(), options)) {
    LOG(ERROR) << "LDE could not start its own DRM/KMS output and seat; check "
                  "that /dev/dri/card* exists and is readable and writable by "
                  "this user, that no other compositor holds DRM master, or "
                  "pass --lde-drm-device=PATH.";
    wayland_server_.reset();
    return false;
  }

  // Ozone's Wayland platform (the default in a KibaOS build) reads
  // WAYLAND_DISPLAY, so LDE's own UI connects to this server as its first
  // client.
  setenv("WAYLAND_DISPLAY", wayland_server_->socket_name().c_str(), 1);

  owns_display_ = true;
  LOG(INFO) << "LDE owns the display (DRM/KMS output + seat input). "
            << "WAYLAND_DISPLAY=" << wayland_server_->socket_name()
            << "; other apps started with that variable become windows on "
               "this compositor.";
  return true;
}

void AshShellInit::StartWaylandServer() {
  // Client surfaces live on the active desk, next to the shell's own windows.
  aura::Window* container = ash::Shell::GetContainer(
      ash::Shell::GetPrimaryRootWindow(),
      ash::desks_util::GetActiveDeskContainerId());
  if (!container) {
    LOG(WARNING) << "No desk window container; the Wayland server is off.";
    return;
  }

  wayland_windows_ = std::make_unique<LdeWaylandWindows>();
  wayland_windows_->Start(container);

  // The callbacks run on this thread. They hold a WeakPtr to the window layer
  // so a frame task posted just before shutdown does nothing once it is gone.
  wayland_server_ = std::make_unique<LdeWaylandServer>(
      base::BindRepeating(&LdeWaylandWindows::OnSurfaceFrame,
                          wayland_windows_->GetWeakPtr()),
      base::BindRepeating(&LdeWaylandWindows::OnSurfaceClosed,
                          wayland_windows_->GetWeakPtr()));

  const std::string socket_name =
      base::CommandLine::ForCurrentProcess()->GetSwitchValueASCII(
          kLdeWaylandSocketSwitch);

  // One wl_output global per display, so a client sees the same screen layout
  // as this desktop.
  std::vector<LdeWaylandServer::OutputInfo> outputs;
  if (display::Screen* screen = display::Screen::Get()) {
    for (const display::Display& display : screen->GetAllDisplays()) {
      if (!display.is_valid() || display.bounds().IsEmpty()) {
        continue;
      }
      LdeWaylandServer::OutputInfo info;
      info.origin = display.bounds().origin();
      info.size = display.bounds().size();
      const float refresh = display.display_frequency();
      info.refresh_milli_hz =
          refresh > 0.0f ? static_cast<int32_t>(std::lround(refresh * 1000.0f))
                         : 60000;
      info.name = display.label().empty() ? std::string("LDE display")
                                          : display.label();
      outputs.push_back(std::move(info));
    }
  }
  if (outputs.empty()) {
    outputs.push_back(LdeWaylandServer::OutputInfo());
    outputs.back().size = gfx::Size(1280, 800);
    outputs.back().name = "LDE-1";
  }

  if (!wayland_server_->Start(socket_name, outputs,
                              LdeWaylandServer::OutputOptions())) {
    LOG(ERROR) << "LDE could not start its Wayland server; the session has no "
                  "Wayland socket.";
    wayland_server_.reset();
    wayland_windows_.reset();
    return;
  }

  LOG(INFO) << "LDE Wayland server is listening on "
            << wayland_server_->socket_name()
            << ". Start another app with WAYLAND_DISPLAY="
            << wayland_server_->socket_name()
            << " and it becomes a window on this desktop.";
}

void AshShellInit::StartShutdownSignalHandling() {
  std::signal(SIGTERM, OnShutdownSignal);
  std::signal(SIGINT, OnShutdownSignal);
  signal_handling_installed_ = true;

  g_shutdown_signal = 0;
  shutdown_poll_timer_.Start(FROM_HERE, kShutdownPollInterval, this,
                             &AshShellInit::OnShutdownPoll);
}

void AshShellInit::StopShutdownSignalHandling() {
  shutdown_poll_timer_.Stop();
  if (!signal_handling_installed_) {
    return;
  }
  std::signal(SIGTERM, SIG_DFL);
  std::signal(SIGINT, SIG_DFL);
  signal_handling_installed_ = false;
}

void AshShellInit::OnShutdownPoll() {
  if (g_shutdown_signal == 0) {
    return;
  }

  LOG(INFO) << "Received signal " << static_cast<int>(g_shutdown_signal)
            << "; stopping Ash.";
  g_shutdown_signal = 0;
  Quit(/*exit_code=*/0);
}

void AshShellInit::Shutdown() {
  // Any one of these means Init() or InitPlatform() started something. The
  // test covers a partial start-up too, so a failed Init() still stops the
  // DRM/KMS server it started before Ozone and releases the D-Bus clients.
  const bool has_state =
      initialised_ || env_ || screen_ || ax_platform_ || wm_state_ ||
      views_delegate_ || local_state_ || signin_prefs_ || user_prefs_ ||
      session_controller_client_ || wallpaper_controller_client_ ||
      data_decoder_provider_ || new_window_delegate_ || system_tray_client_ ||
      holding_space_client_ || holding_space_model_ || login_screen_client_ ||
      app_list_client_ || app_list_model_ ||
      app_list_search_model_ || quick_app_access_model_ ||
      context_factory_ || keyboard_ui_factory_ ||
      wayland_server_ || wayland_windows_ || widgets_ || assistant_ ||
      dbus_clients_initialised_ || dbus_bus_ || input_method_initialised_ ||
      input_method_manager_initialised_ ||
      system_location_provider_initialised_ ||
      statistics_provider_loading_started_ || run_loop_ ||
      signal_handling_installed_ || glue_ != nullptr ||
      owns_display_ || platform_clients_available_ ||
      bluetooth_backend_ != BluetoothBackend::kNone ||
      ash::LoginState::IsInitialized() || main_fd_watcher_ ||
      main_fd_watcher_io_thread_;
  if (!has_state) {
    return;
  }
  const bool was_initialised = initialised_;

  if (run_loop_) {
    run_loop_->Quit();
  }

  StopShutdownSignalHandling();

  session_controller_client_.reset();

  if (ash::Shell::HasInstance()) {
    // Drop the dock bridge before any shell window goes away: the window list
    // callback holds the UI-side registry, and the command holds the server.
    if (wayland_server_) {
      wayland_server_->SetWindowListCallback({});
    }
    ash::kibaos::SetKibaRemoteWindowCommand({});
    ash::kibaos::SetKibaRemoteWindows({});

    // The card is parented to the root window and the widgets to a shell
    // container, so they have to go before the shell destroys its windows.
    // When another compositor owns the display, the Wayland server goes before
    // the windows it draws into, and joins its own thread, so no frame arrives
    // after the windows are gone. When LDE owns the display (owns_display_),
    // LDE's own UI is a client of that server, so the shell goes first and the
    // server stops after its last client is gone.
    if (!owns_display_) {
      wayland_server_.reset();
      wayland_windows_.reset();
    }
    widgets_.reset();
    assistant_.reset();
    // The Settings window observes shell-owned controllers, so close it before
    // the shell and its controllers go away.
    CloseLumenSettingsWindow();
    ash::kibaos::SetKibaSettingsLauncher({});

    // The app list controller calls its client when the shell destroys it, so
    // clear the client and the active models first.
    if (ash::AppListControllerImpl* app_list_controller =
            ash::Shell::Get()->app_list_controller()) {
      app_list_controller->ClearActiveModel();
      app_list_controller->SetClient(nullptr);
    }
    app_list_client_.reset();
    app_list_model_.reset();
    app_list_search_model_.reset();
    quick_app_access_model_.reset();

    // Stop event dispatch before tearing the shell down, as Chrome's browser
    // process did; Ash asserts on this in debug builds.
    ash::Shell::Get()->ShutdownEventDispatch();

    LOG(INFO) << "Shutting down Ash shell...";
    ash::Shell::DeleteInstance();

    // The shell's wallpaper controller and system tray used these; drop them
    // after the shell. The NewWindowDelegate global must go after the shell too.
    wallpaper_controller_client_.reset();
    data_decoder_provider_.reset();
    system_tray_client_.reset();
    new_window_delegate_.reset();
    login_screen_client_.reset();
    holding_space_client_.reset();
    holding_space_model_.reset();

    if (owns_display_) {
      wayland_server_.reset();
      owns_display_ = false;
    }
  }
  if (owns_display_ || wayland_server_ || wayland_windows_) {
    // Whatever is left goes before the rest of the embedder pieces: the server
    // started in InitPlatform() when no shell was created, or a server/window
    // pair that was never attached to a shell.
    wayland_server_.reset();
    wayland_windows_.reset();
    owns_display_ = false;
  }

  wm_state_.reset();

  // Partial start-up may have installed these without creating a shell.
  wallpaper_controller_client_.reset();
  data_decoder_provider_.reset();
  system_tray_client_.reset();
  new_window_delegate_.reset();
  login_screen_client_.reset();
  holding_space_client_.reset();
  holding_space_model_.reset();
  app_list_client_.reset();
  app_list_model_.reset();
  app_list_search_model_.reset();
  quick_app_access_model_.reset();

  if (input_method_manager_initialised_) {
    ash::input_method::InputMethodManager::Shutdown();
    input_method_manager_initialised_ = false;
  }
  if (system_location_provider_initialised_) {
    ash::SystemLocationProvider::Shutdown();
    system_location_provider_initialised_ = false;
  }
  if (statistics_provider_loading_started_) {
    ash::system::StatisticsProvider::GetInstance()->Shutdown();
    statistics_provider_loading_started_ = false;
  }

  // The clients must outlive the shell: ash::Shell's destructor removes its
  // power observers and calls PowerStatus::Shutdown(), which needs a live
  // PowerManagerClient.
  if (dbus_clients_initialised_) {
    // NetworkHandler observes the shill clients, so it goes before them.
    ash::NetworkHandler::Shutdown();
    ash::shill_clients::Shutdown();
    ash::HermesManagerClient::Shutdown();
    ash::HermesEuiccClient::Shutdown();
    ash::HermesProfileClient::Shutdown();
    ash::TypecdClient::Shutdown();
    ash::SystemClockClient::Shutdown();
    ash::HumanPresenceDBusClient::Shutdown();
    ash::DlcserviceClient::Shutdown();
    ash::UpdateEngineClient::Shutdown();
    ash::UserDataAuthClient::Shutdown();
    // The handler observes the audio client, so it goes first.
    ash::CrasAudioHandler::Shutdown();
    ash::CrasAudioClient::Shutdown();
    ash::SessionManagerClient::Shutdown();
    if (chromeos::PowerPolicyController::IsInitialized()) {
      chromeos::PowerPolicyController::Shutdown();
    }
    chromeos::PowerManagerClient::Shutdown();
    dbus_clients_initialised_ = false;
  }
  if (bluetooth_backend_ != BluetoothBackend::kNone) {
    // Stop the Bluetooth config service and the adapter while its D-Bus
    // manager is still alive; then stop the manager itself.
    ash::bluetooth_config::Shutdown();
    device::BluetoothAdapterFactory::Shutdown();
    if (bluetooth_backend_ == BluetoothBackend::kFloss) {
      floss::FlossDBusManager::Shutdown();
    } else {
      bluez::BluezDBusManager::Shutdown();
    }
    bluetooth_backend_ = BluetoothBackend::kNone;
  }
  if (dbus_bus_) {
    // Last, because the client destructors above unregister their objects and
    // match rules from this bus.
    dbus_bus_->ShutdownAndBlock();
    dbus_bus_.reset();
  }

  main_fd_watcher_.reset();
  main_fd_watcher_io_thread_.reset();

  // Order matters: the screen, ViewsDelegate, prefs and the compositor must
  // outlive the shell and the widgets it owns.
  if (env_) {
    env_->set_context_factory(nullptr);
  }
  env_.reset();
  screen_.reset();
  views_delegate_.reset();
  user_prefs_.reset();
  signin_prefs_.reset();
  local_state_.reset();
  context_factory_.reset();
  keyboard_ui_factory_.reset();
  ax_platform_.reset();

  if (input_method_initialised_) {
    ui::ShutdownInputMethod();
    input_method_initialised_ = false;
  }

  if (ash::LoginState::IsInitialized()) {
    ash::LoginState::Shutdown();
  }

  glue_ = nullptr;
  initialised_ = false;
  platform_clients_available_ = false;
  if (was_initialised) {
    LOG(INFO) << "Ash shell shut down.";
  } else {
    LOG(INFO) << "Partial start-up cleaned up.";
  }
}

}  // namespace kibaos
