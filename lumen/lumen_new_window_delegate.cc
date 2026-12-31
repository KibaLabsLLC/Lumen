// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/lumen_new_window_delegate.h"

#include <string>
#include <utility>
#include <vector>

#include "ash/system/kibaos/kiba_app_launcher.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/process/launch.h"
#include "base/process/process.h"
#include "base/task/task_traits.h"
#include "base/task/thread_pool.h"
#include "lumen/kibaos_paths.h"
#include "url/gurl.h"

namespace kibaos {

namespace {

// Hands |target| (a file path or an http/https URL) to the session's default
// handler. The short-lived shell starts it in the background so the handler
// outlives Lumen and can never become a zombie.
bool OpenWithDefaultHandler(const std::string& target) {
  if (target.empty()) {
    return false;
  }
  std::vector<std::string> command = {
      "/bin/sh", "-c", "exec xdg-open \"$1\" >/dev/null 2>&1 &",
      "kibaos-open", target};
  base::LaunchOptions options;
  // Desktop apps need their normal privileges, including setuid helpers and
  // sandbox setup, which PR_SET_NO_NEW_PRIVS would block.
  options.allow_new_privs = true;
  options.new_process_group = true;
  base::Process process = base::LaunchProcess(command, options);
  if (!process.IsValid()) {
    return false;
  }
  base::ThreadPool::PostTask(
      FROM_HERE,
      {base::MayBlock(), base::TaskPriority::BEST_EFFORT,
       base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
      base::BindOnce(
          [](base::Process launched) { launched.WaitForExit(nullptr); },
          std::move(process)));
  return true;
}

bool IsOpenableScheme(const std::string& scheme) {
  return scheme == "http" || scheme == "https" || scheme == "ftp" ||
         scheme == "file";
}

}  // namespace

LumenNewWindowDelegate::LumenNewWindowDelegate() = default;

LumenNewWindowDelegate::~LumenNewWindowDelegate() = default;

// LDE has no browser process, so tab and window requests do nothing.
void LumenNewWindowDelegate::NewTab() {}

void LumenNewWindowDelegate::NewWindow(bool, bool) {}

void LumenNewWindowDelegate::NewWindowForDetachingTab(
    aura::Window*,
    const ui::OSExchangeData&,
    ash::NewWindowDelegate::NewWindowForDetachingTabCallback) {}

void LumenNewWindowDelegate::OpenUrl(
    const GURL& url,
    ash::NewWindowDelegate::OpenUrlFrom,
    ash::NewWindowDelegate::Disposition) {
  if (!url.is_valid() || !IsOpenableScheme(std::string(url.scheme()))) {
    return;
  }
  OpenWithDefaultHandler(url.spec());
}

void LumenNewWindowDelegate::OpenCalculator() {}

void LumenNewWindowDelegate::OpenFileManager() {
  ash::kibaos::OpenKibaApp(ash::kibaos::KibaApp::kFiles);
}

void LumenNewWindowDelegate::OpenDownloadsFolder(const AccountId&) {
  const base::FilePath downloads = GetPrimaryUserDownloadsPath();
  if (!downloads.empty() && base::DirectoryExists(downloads)) {
    OpenWithDefaultHandler(downloads.value());
    return;
  }
  ash::kibaos::OpenKibaApp(ash::kibaos::KibaApp::kFiles);
}

void LumenNewWindowDelegate::OpenCrosh() {
  // LDE's terminal takes the place of Crosh for a local shell.
  ash::kibaos::OpenKibaApp(ash::kibaos::KibaApp::kTerminal);
}

void LumenNewWindowDelegate::OpenDiagnostics() {}

void LumenNewWindowDelegate::OpenGetHelp() {}

void LumenNewWindowDelegate::RestoreTab(const AccountId&) {}

void LumenNewWindowDelegate::ShowShortcutCustomizationApp() {
  // LDE has no separate shortcut app; Settings is where its desktop controls
  // live.
  ash::kibaos::OpenKibaApp(ash::kibaos::KibaApp::kSettings);
}

void LumenNewWindowDelegate::ShowTaskManager(bool) {}

void LumenNewWindowDelegate::OpenFeedbackPage(
    ash::NewWindowDelegate::FeedbackSource,
    const std::string&) {}

void LumenNewWindowDelegate::OpenPersonalizationHub() {
  ash::kibaos::OpenKibaApp(ash::kibaos::KibaApp::kSettings);
}

void LumenNewWindowDelegate::OpenCaptivePortalSignin(const GURL& url) {
  OpenUrl(url, ash::NewWindowDelegate::OpenUrlFrom::kUserInteraction,
          ash::NewWindowDelegate::Disposition::kNewWindow);
}

void LumenNewWindowDelegate::OpenFile(const base::FilePath& file_path) {
  // A missing file or an app that cannot be started is not a dead end: show
  // the user's files instead, so they can find the item or pick another one.
  if (file_path.empty() || !base::PathExists(file_path) ||
      !OpenWithDefaultHandler(file_path.value())) {
    ash::kibaos::OpenKibaApp(ash::kibaos::KibaApp::kFiles);
  }
}

}  // namespace kibaos
