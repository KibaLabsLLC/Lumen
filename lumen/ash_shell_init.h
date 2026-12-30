// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_ASH_SHELL_INIT_H_
#define LUMEN_ASH_SHELL_INIT_H_

// AshShellInit owns the lifetime of the Ash shell for the Lumen executable,
// which is the KibaDE desktop entry point: the "chrome" binary that a KibaOS
// session starts instead of Chrome. It brings up the platform pieces Ash
// expects from its embedder (Ozone, GL, the display::Screen, a ViewsDelegate,
// local-state prefs and LDE's own in-process compositor), creates the shell,
// runs the UI message loop and tears everything down again.
//
// The compositor and the virtual-keyboard factory are LDE's own classes
// (lumen/lumen_context_factory.h, lumen/lumen_keyboard_ui_factory.h), so this
// file needs no test support and the //lumen targets are production targets.

#include <memory>

#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/timer/timer.h"

class PrefService;

namespace dbus {
class Bus;
}

namespace aura {
class Env;
class ScreenOzone;
}

namespace base {
class FileDescriptorWatcher;
class RunLoop;
class Thread;
}

namespace ash {
class AppListModel;
class HoldingSpaceModel;
class QuickAppAccessModel;
class SearchModel;
}  // namespace ash

namespace keyboard {
class KeyboardUIFactory;
}

namespace wm {
class WMState;
}

namespace kibaos {

class KibaAssistant;
class KibaWidgets;
class LdeWaylandServer;
class LdeWaylandWindows;
class LumenAXPlatform;
class LumenAppListClient;
class LumenContextFactory;
class LumenDataDecoderProvider;
class LumenHoldingSpaceClient;
class LumenLoginScreenClient;
class LumenNewWindowDelegate;
class LumenSessionControllerClient;
class LumenSystemTrayClient;
class LumenViewsDelegate;
class LumenWallpaperControllerClient;
class ShellGlue;

class AshShellInit {
 public:
  AshShellInit();
  ~AshShellInit();

  AshShellInit(const AshShellInit&) = delete;
  AshShellInit& operator=(const AshShellInit&) = delete;

  // Initialises Ozone/GL/IME, the display::Screen, the ViewsDelegate and the
  // shell prefs, then creates ash::Shell using the delegate owned by |glue|.
  // Must be called on the UI thread after ShellGlue::Init() has succeeded.
  // Returns true on success.
  bool Init(ShellGlue* glue);

  // Runs the Ash UI message loop until Shutdown(), Quit() or a termination
  // signal is received. Returns the exit code supplied to Quit(), or 0.
  int Run();

  // Quits the message loop started by Run() with the given |exit_code|. Safe to
  // call before Run(), in which case Run() returns immediately.
  void Quit(int exit_code);

  // Destroys ash::Shell and all Ash-owned subsystems. Safe to call more than
  // once and from the destructor.
  void Shutdown();

 private:
  // Installs the embedder pieces Ash expects before ash::Shell exists.
  bool InitPlatform();

  // Installs SIGTERM/SIGINT handlers and starts polling for them on the UI
  // thread. KibaOS' session manager stops the UI with SIGTERM.
  void StartShutdownSignalHandling();
  void StopShutdownSignalHandling();
  void OnShutdownPoll();

  // Starts LDE's own display server before Ozone comes up: the server opens a
  // DRM/KMS output, reads seat input and publishes its socket, then LDE's own
  // UI connects to it through Ozone Wayland. Called from InitPlatform() with
  // --lde-drm. Returns false when no DRM/KMS output can be set.
  bool StartSelfHostedWaylandServer();

  // Starts LDE's Wayland server, so the session is the Wayland server for other
  // apps as well as their client. Called from Init() with --lde-wayland-server.
  void StartWaylandServer();

  // True while the chromeos D-Bus clients exist. Ash reads them during
  // start-up, and they must outlive ash::Shell.
  bool dbus_clients_initialised_ = false;
  // True when powerd answered on the system bus. A bus without it is not a
  // ChromeOS platform bus, so Ash's own clients stay fake there too.
  bool platform_clients_available_ = false;
  // Which D-Bus backend backs device::BluetoothAdapterFactory, so Shutdown
  // stops the same one after the adapter is shut down.
  enum class BluetoothBackend { kNone, kBluez, kFloss };
  BluetoothBackend bluetooth_backend_ = BluetoothBackend::kNone;

  // The desktop widgets on the wallpaper container, live for as long as the
  // shell is.
  std::unique_ptr<KibaWidgets> widgets_;
  // The Gummi assistant card, live for as long as the shell is. Empty when
  // there is no session bus for org.kibaos.Kiba1.
  std::unique_ptr<KibaAssistant> assistant_;
  // LDE's Wayland server. It exists with --lde-wayland-server (socket-only,
  // with wayland_windows_ showing client surfaces in Aura windows) or with
  // --lde-drm (started before Ozone, composing and scanning out the desktop
  // itself). wayland_windows_ exists only with --lde-wayland-server. In socket
  // mode the server goes before the windows it draws into, and both go before
  // ash::Shell::DeleteInstance(): their windows live in a shell container. In
  // self-hosted mode the shell (the server's client) goes first and the server
  // stops after it.
  std::unique_ptr<LdeWaylandServer> wayland_server_;
  std::unique_ptr<LdeWaylandWindows> wayland_windows_;
  // True when wayland_server_ was started before Ozone and owns DRM/KMS output
  // and seat input (--lde-drm).
  bool owns_display_ = false;
  // The system D-Bus connection the platform clients use. Null when no bus
  // answered, in which case the clients run as fakes.
  scoped_refptr<dbus::Bus> dbus_bus_;
  std::unique_ptr<base::Thread> main_fd_watcher_io_thread_;
  std::unique_ptr<base::FileDescriptorWatcher> main_fd_watcher_;
  std::unique_ptr<PrefService> local_state_;
  std::unique_ptr<PrefService> signin_prefs_;
  std::unique_ptr<PrefService> user_prefs_;
  std::unique_ptr<LumenSessionControllerClient> session_controller_client_;
  // Ash's embedder-side wallpaper client and the in-process data_decoder
  // service. LDE has no browser process to provide either; both outlive
  // ash::Shell because its wallpaper controller uses them.
  std::unique_ptr<LumenWallpaperControllerClient> wallpaper_controller_client_;
  std::unique_ptr<LumenDataDecoderProvider> data_decoder_provider_;
  // Ash delegates browser-window actions and system tray settings to these
  // embedder clients. LDE has no browser process, so both are safe no-ops
  // (settings open the native Lumen Settings window). The tray client belongs
  // to the shell's model and both outlive ash::Shell.
  std::unique_ptr<LumenNewWindowDelegate> new_window_delegate_;
  std::unique_ptr<LumenSystemTrayClient> system_tray_client_;
  // Holding space and login-screen embedder clients. The model is owned here
  // and registered for the active user; all of it outlives ash::Shell.
  std::unique_ptr<LumenHoldingSpaceClient> holding_space_client_;
  std::unique_ptr<ash::HoldingSpaceModel> holding_space_model_;
  std::unique_ptr<LumenLoginScreenClient> login_screen_client_;
  // App list models and the embedder client. LDE has no browser process, so
  // the client fills the model with installed XDG desktop apps and launches
  // them from their desktop entries.
  std::unique_ptr<ash::AppListModel> app_list_model_;
  std::unique_ptr<ash::SearchModel> app_list_search_model_;
  std::unique_ptr<ash::QuickAppAccessModel> quick_app_access_model_;
  std::unique_ptr<LumenAppListClient> app_list_client_;
  std::unique_ptr<aura::Env> env_;
  std::unique_ptr<aura::ScreenOzone> screen_;
  std::unique_ptr<LumenAXPlatform> ax_platform_;
  std::unique_ptr<wm::WMState> wm_state_;
  std::unique_ptr<LumenViewsDelegate> views_delegate_;
  std::unique_ptr<LumenContextFactory> context_factory_;
  std::unique_ptr<keyboard::KeyboardUIFactory> keyboard_ui_factory_;
  std::unique_ptr<base::RunLoop> run_loop_;
  base::RepeatingTimer shutdown_poll_timer_;
  raw_ptr<ShellGlue> glue_ = nullptr;
  bool initialised_ = false;
  bool quit_requested_ = false;
  bool input_method_initialised_ = false;
  bool input_method_manager_initialised_ = false;
  bool system_location_provider_initialised_ = false;
  bool statistics_provider_loading_started_ = false;
  bool signal_handling_installed_ = false;
  int exit_code_ = 0;
};

}  // namespace kibaos

#endif  // LUMEN_ASH_SHELL_INIT_H_
