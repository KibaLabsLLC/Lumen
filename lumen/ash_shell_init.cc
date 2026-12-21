// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/ash_shell_init.h"

#include <csignal>
#include <memory>
#include <stdlib.h>
#include <string>
#include <utility>

#include "ash/shell.h"
#include "ash/shell_init_params.h"
#include "ash/wm/desks/desks_util.h"
#include "base/check.h"
#include "base/command_line.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/memory/scoped_refptr.h"
#include "base/run_loop.h"
#include "base/time/time.h"
#include "chromeos/ash/components/audio/audio_devices_pref_handler_impl.h"
#include "chromeos/ash/components/audio/cras_audio_handler.h"
#include "chromeos/ash/components/dbus/audio/cras_audio_client.h"
#include "chromeos/ash/components/dbus/session_manager/session_manager_client.h"
#include "chromeos/ash/components/dbus/shill/shill_clients.h"
#include "chromeos/ash/components/network/network_handler.h"
#include "chromeos/dbus/power/power_manager_client.h"
#include "chromeos/dbus/power/power_policy_controller.h"
#include "components/prefs/pref_service.h"
#include "dbus/bus.h"
#include "lumen/kibaos_assistant.h"
#include "lumen/kibaos_prefs.h"
#include "lumen/kibaos_shell_glue.h"
#include "lumen/kibaos_widgets.h"
#include "lumen/lumen_context_factory.h"
#include "lumen/wayland/lde_wayland_server.h"
#include "lumen/wayland/lde_wayland_windows.h"
#include "lumen/lumen_keyboard_ui_factory.h"
#include "lumen/lumen_shell_delegate.h"
#include "lumen/lumen_views_delegate.h"
#include "mojo/public/cpp/bindings/pending_remote.h"
#include "third_party/cros_system_api/dbus/audio/dbus-constants.h"
#include "third_party/cros_system_api/dbus/login_manager/dbus-constants.h"
#include "third_party/cros_system_api/dbus/shill/dbus-constants.h"
#include "ui/aura/screen_ozone.h"
#include "ui/aura/window.h"
#include "ui/base/ime/init/input_method_initializer.h"
#include "ui/display/display.h"
#include "ui/display/screen.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gl/gpu_preference.h"
#include "ui/gl/init/gl_factory.h"
#include "ui/ozone/public/ozone_platform.h"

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

}  // namespace

AshShellInit::AshShellInit() = default;

AshShellInit::~AshShellInit() {
  Shutdown();
}

bool AshShellInit::InitPlatform() {
  auto* command_line = base::CommandLine::ForCurrentProcess();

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

  // Ash creates Views widgets (shelf, system tray, ...) during shell start-up.
  views_delegate_ = std::make_unique<LumenViewsDelegate>();

  // Ash reads local-state prefs throughout start-up; Chrome used to provide
  // this from the browser process.
  local_state_ = CreateLocalState();
  if (!local_state_) {
    LOG(ERROR) << "Failed to create the shell local-state PrefService.";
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
  // Leave native_display_delegate empty: ash::Shell falls back to
  // ui::OzonePlatform::CreateNativeDisplayDelegate(), which is the real
  // (X11/Wayland/DRM) display delegate for the configured platform. Passing a
  // fake delegate here would hide the actual displays from the desktop.

  LOG(INFO) << "Creating Ash shell...";
  ash::Shell::CreateInstance(std::move(shell_init_params));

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

  // The wl_output global reports the primary display, so a client sizes its
  // surface the same way a window on this desktop is sized.
  gfx::Size output_size;
  if (display::Screen* screen = display::Screen::Get()) {
    output_size = screen->GetPrimaryDisplay().bounds().size();
  }

  if (!wayland_server_->Start(socket_name, output_size)) {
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
      initialised_ || screen_ || views_delegate_ || local_state_ ||
      context_factory_ || keyboard_ui_factory_ || wayland_server_ ||
      wayland_windows_ || widgets_ || assistant_ ||
      dbus_clients_initialised_ || dbus_bus_ || input_method_initialised_ ||
      run_loop_ || signal_handling_installed_ || glue_ != nullptr ||
      owns_display_ || platform_clients_available_;
  if (!has_state) {
    return;
  }
  const bool was_initialised = initialised_;

  if (run_loop_) {
    run_loop_->Quit();
  }

  StopShutdownSignalHandling();

  if (ash::Shell::HasInstance()) {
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

    // Stop event dispatch before tearing the shell down, as Chrome's browser
    // process did; Ash asserts on this in debug builds.
    ash::Shell::Get()->ShutdownEventDispatch();

    LOG(INFO) << "Shutting down Ash shell...";
    ash::Shell::DeleteInstance();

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

  // The clients must outlive the shell: ash::Shell's destructor removes its
  // power observers and calls PowerStatus::Shutdown(), which needs a live
  // PowerManagerClient.
  if (dbus_clients_initialised_) {
    // NetworkHandler observes the shill clients, so it goes before them.
    ash::NetworkHandler::Shutdown();
    ash::shill_clients::Shutdown();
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
  if (dbus_bus_) {
    // Last, because the client destructors above unregister their objects and
    // match rules from this bus.
    dbus_bus_->ShutdownAndBlock();
    dbus_bus_.reset();
  }

  // Order matters: the screen, ViewsDelegate, prefs and the compositor must
  // outlive the shell and the widgets it owns.
  screen_.reset();
  views_delegate_.reset();
  local_state_.reset();
  context_factory_.reset();
  keyboard_ui_factory_.reset();

  if (input_method_initialised_) {
    ui::ShutdownInputMethod();
    input_method_initialised_ = false;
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
