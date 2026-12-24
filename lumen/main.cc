// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// KibaOS / Lumen entry point. This is the "chrome" binary that a KibaDE
// session starts in place of the Chromium browser: it brings the process up the
// way the browser process used to, then hands off to the Ash shell and Aura.

#include <cstdio>
#include <memory>
#include <string>

#include "ash/constants/ash_paths.h"
#include "ash/constants/chrome_switches.h"
#include "base/at_exit.h"
#include "base/base_paths.h"
#include "base/containers/span.h"
#include "base/base_switches.h"
#include "base/command_line.h"
#include "base/environment.h"
#include "base/feature_list.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/i18n/icu_util.h"
#include "base/logging.h"
#include "base/logging/logging_settings.h"
#include "base/message_loop/message_pump_type.h"
#include "base/path_service.h"
#include "base/power_monitor/power_monitor.h"
#include "base/power_monitor/power_monitor_device_source.h"
#include "base/system/system_monitor.h"
#include "base/task/single_thread_task_executor.h"
#include "base/task/thread_pool/thread_pool_instance.h"
#include "chromeos/dbus/constants/dbus_paths.h"
#include "lumen/ash_shell_init.h"
#include "lumen/icu_data.h"
#include "lumen/kibaos_environment.h"
#include "lumen/kibaos_shell_glue.h"
#include "mojo/core/embedder/embedder.h"
#include "ui/base/resource/resource_bundle.h"
#include "ui/base/resource/resource_scale_factor.h"
#include "ui/base/ui_base_paths.h"

namespace {

bool InitializeUserDataDir() {
  base::FilePath user_data_dir =
      base::CommandLine::ForCurrentProcess()->GetSwitchValuePath(
          ash::chrome_switches::kUserDataDir);
  auto environment = base::Environment::Create();
  if (user_data_dir.empty()) {
    const std::string env_user_data_dir =
        environment->GetVar("CHROME_USER_DATA_DIR").value_or(std::string());
    if (!env_user_data_dir.empty()) {
      user_data_dir = base::FilePath::FromUTF8Unsafe(env_user_data_dir);
    } else {
      const std::string data_home =
          environment->GetVar("XDG_DATA_HOME").value_or(std::string());
      if (!data_home.empty()) {
        user_data_dir = base::FilePath::FromUTF8Unsafe(data_home)
                            .Append("kibaos/chromiumos-ash");
      } else {
        base::FilePath home;
        if (!base::PathService::Get(base::DIR_HOME, &home)) {
          return false;
        }
        user_data_dir = home.Append(".local/share/kibaos/chromiumos-ash");
      }
    }
  }
  if (user_data_dir.empty()) {
    return false;
  }
  return base::PathService::OverrideAndCreateIfNeeded(
      ash::DIR_USER_DATA, user_data_dir, false, true);
}

// Ash resolves its paks and, when the binary has no ICU data of its own, the
// ICU data file through base::DIR_ASSETS. Chrome's browser process used to
// point that key at the installed resources; Lumen points it at the directory
// of its own binary, which is where the build puts chrome_100_percent.pak,
// resources.pak and locales/en-US.pak.
void SetAssetPath() {
  base::FilePath exe_path;
  if (!base::PathService::Get(base::FILE_EXE, &exe_path)) {
    LOG(ERROR) << "Cannot find the Lumen binary path.";
    return;
  }
  base::PathService::Override(base::DIR_ASSETS, exe_path.DirName());
}

// Creates the process-wide ResourceBundle before Ash reads a string or an
// image. ResourceBundle stops the process when the locale pak path exists but
// the file cannot be loaded, so that path is taken only when the file is
// there. Without the paks the shell starts with empty strings instead of
// stopping, which keeps a build that has no paks usable for testing.
//
// Chrome loads three packs: the locale pack, chrome_100_percent.pak (the scaled
// images) and resources.pak (everything unscaled), and Ash looks up unscaled
// images through the bundle, so Lumen loads the same three from its own
// directory.
void InitResourceBundle() {
  base::FilePath assets;
  if (!base::PathService::Get(base::DIR_ASSETS, &assets)) {
    LOG(ERROR) << "No asset directory; the shell has no resources.";
    return;
  }

  const base::FilePath common_pak =
      assets.AppendASCII("chrome_100_percent.pak");
  const base::FilePath resources_pak = assets.AppendASCII("resources.pak");
  const base::FilePath locale_pak =
      assets.AppendASCII("locales").AppendASCII("en-US.pak");

  if (base::PathExists(locale_pak)) {
    ui::ResourceBundle::InitSharedInstanceWithLocale(
        "en-US", nullptr, ui::ResourceBundle::LOAD_COMMON_RESOURCES);
    if (!base::PathExists(common_pak)) {
      LOG(ERROR) << "Missing " << common_pak.value()
                 << "; the shell has no images or icons.";
    }
  } else {
    LOG(WARNING) << "Missing " << locale_pak.value()
                 << "; the shell runs with empty strings.";
    // An empty buffer creates the shared instance without a locale pak. The
    // common pak, when it is there, still gives Ash its images.
    ui::ResourceBundle::InitSharedInstanceWithBuffer({}, ui::k100Percent);
    if (base::PathExists(common_pak)) {
      ui::ResourceBundle::GetSharedInstance().AddDataPackFromPath(
          common_pak, ui::k100Percent);
    }
  }

  // The unscaled pack. Its resources are density independent, so the bundle
  // has to be told they have no scale factor.
  if (base::PathExists(resources_pak)) {
    ui::ResourceBundle::GetSharedInstance().AddDataPackFromPath(
        resources_pak, ui::kScaleFactorNone);
  } else {
    LOG(WARNING) << "Missing " << resources_pak.value()
                 << "; the unscaled Ash images are not available.";
  }
}

}  // namespace

int main(int argc, char** argv) {
  // Required by base:: utilities (registers atexit handlers, etc.)
  base::AtExitManager at_exit;
  base::CommandLine::Init(argc, argv);

  logging::LoggingSettings logging_settings;
  logging_settings.logging_dest = logging::LOG_TO_STDERR;
  logging::InitLogging(logging_settings);

  // First line of every run, so a log makes it clear which desktop started.
  // The binary file is still called "chrome" (see lumen/BUILD.gn).
  LOG(INFO) << "LDE (Lumen DE) start-up; version " << kibaos::GetVersionString()
            << ".";

  base::CommandLine* command_line = base::CommandLine::ForCurrentProcess();

  // The session manager and packaging tools probe the desktop entry point for
  // its version the same way they probe Chrome.
  if (command_line->HasSwitch("version")) {
    std::printf("%s\n", kibaos::GetVersionString().c_str());
    return 0;
  }

  // Lumen uses the same multi-threaded infrastructure Chrome's browser process
  // did: Mojo IPC, preference storage and the clipboard all need the global
  // thread pool.
  base::ThreadPoolInstance::CreateAndStartWithDefaultParams("kibaos");

  // The asset key must be set before ICU looks for its data file.
  SetAssetPath();

  // LDE carries the ICU tables in its own binary (lumen/icu_data.h), so a
  // session needs no icudtl.dat: the build links the data in
  // (lumen/BUILD.gn, lde_icu_data_file). A build that found no data file links
  // an empty blob, and this falls back to the file, the way Chrome does.
  const base::span<const uint8_t> icu_data = kibaos::EmbeddedIcuData();
  const bool icu_loaded =
      icu_data.empty() ? base::i18n::InitializeICU()
                       : base::i18n::InitializeICUFromStaticData(icu_data);
  if (!icu_loaded) {
    // Say how much data the binary holds and whether the file is there,
    // because the two causes need different fixes: a build that linked no data,
    // or a binary that runs from a directory other than its build directory.
    base::FilePath assets;
    base::PathService::Get(base::DIR_ASSETS, &assets);
    const base::FilePath icu_file = assets.AppendASCII("icudtl.dat");
    LOG(ERROR) << "Failed to load the ICU data. The binary holds "
               << icu_data.size() << " bytes of it, and " << icu_file.value()
               << " is "
               << (base::PathExists(icu_file) ? "there" : "not there")
               << ". The build must link the data (lumen/BUILD.gn: "
                  "lde_icu_data_file) or put icudtl.dat next to the binary.";
    return 1;
  }

  if (!InitializeUserDataDir()) {
    LOG(ERROR) << "Failed to initialize the LDE user data directory.";
    return 1;
  }
  ash::RegisterPathProvider();
  chromeos::dbus_paths::RegisterPathProvider();

  // ui::DIR_LOCALES (base::DIR_ASSETS/locales) is a ui path key, not a base
  // one, so its provider has to be registered before the bundle looks it up.
  ui::RegisterPathProvider();
  InitResourceBundle();

  // Honour --enable-features / --disable-features like Chrome does, so the
  // session can tune Ash from its command line.
  auto feature_list = std::make_unique<base::FeatureList>();
  feature_list->InitFromCommandLine(
      command_line->GetSwitchValueASCII(switches::kEnableFeatures),
      command_line->GetSwitchValueASCII(switches::kDisableFeatures));
  base::FeatureList::SetInstance(std::move(feature_list));

  // Must run after the feature list exists and before Mojo starts, so features
  // can configure the ipcz node.
  mojo::core::InitFeatures();
  mojo::core::Init();

  std::unique_ptr<base::SystemMonitor> system_monitor;
  if (!base::SystemMonitor::Get()) {
    system_monitor = std::make_unique<base::SystemMonitor>();
  }

  // Ash's power, display and session code observes base::PowerMonitor.
  base::PowerMonitor::GetInstance()->Initialize(
      std::make_unique<base::PowerMonitorDeviceSource>());

  // A single-thread UI task executor is required for Aura/Ash.
  base::SingleThreadTaskExecutor main_task_executor(
      base::MessagePumpType::UI);

  // KibaOS glue: instantiates the shell delegate and initialises the
  // KibaOS path/environment utilities before Ash sees them.
  kibaos::ShellGlue glue;
  if (!glue.Init()) {
    LOG(ERROR) << "KibaOS ShellGlue::Init() failed – aborting.";
    return 1;
  }

  // Create Ash and hand the shell delegate over.
  kibaos::AshShellInit ash_shell_init;
  if (!ash_shell_init.Init(&glue)) {
    LOG(ERROR) << "KibaOS AshShellInit::Init() failed – aborting.";
    return 1;
  }

  // Run the Ash shell until it is asked to quit.
  const int exit_code = ash_shell_init.Run();

  // Explicit shutdown before returning so destructors run in a well-defined
  // order.
  ash_shell_init.Shutdown();

  mojo::core::ShutDown();
  base::ThreadPoolInstance::Get()->Shutdown();

  return exit_code;
}
