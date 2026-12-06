// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// KibaOS / Lumen entry point. This is the "chrome" binary that a KibaDE
// session starts in place of the Chromium browser: it brings the process up the
// way the browser process used to, then hands off to the Ash shell and Aura.

#include <cstdio>
#include <memory>

#include "base/at_exit.h"
#include "base/base_switches.h"
#include "base/command_line.h"
#include "base/feature_list.h"
#include "base/i18n/icu_util.h"
#include "base/logging.h"
#include "base/logging/logging_settings.h"
#include "base/message_loop/message_pump_type.h"
#include "base/power_monitor/power_monitor.h"
#include "base/power_monitor/power_monitor_device_source.h"
#include "base/task/single_thread_task_executor.h"
#include "base/task/thread_pool/thread_pool_instance.h"
#include "lumen/ash_shell_init.h"
#include "lumen/kibaos_environment.h"
#include "lumen/kibaos_shell_glue.h"
#include "mojo/core/embedder/embedder.h"

int main(int argc, char** argv) {
  // Required by base:: utilities (registers atexit handlers, etc.)
  base::AtExitManager at_exit;
  base::CommandLine::Init(argc, argv);

  logging::LoggingSettings logging_settings;
  logging_settings.logging_dest = logging::LOG_TO_STDERR;
  logging::InitLogging(logging_settings);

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

  base::i18n::InitializeICU();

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
