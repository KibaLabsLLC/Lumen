// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_LUMEN_NEW_WINDOW_DELEGATE_H_
#define LUMEN_LUMEN_NEW_WINDOW_DELEGATE_H_

#include <string>

#include "ash/public/cpp/new_window_delegate.h"
#include "base/functional/bind.h"
#include "base/functional/callback.h"
#include "ui/display/types/display_constants.h"

class AccountId;
class GURL;

namespace aura {
class Window;
}

namespace base {
class FilePath;
}

namespace ui {
class OSExchangeData;
}

namespace kibaos {

// Ash's NewWindowDelegate asks the embedder to open browser windows and pages.
// LDE has no browser process, so tab and window requests are safe no-ops.
// Requests that have a desktop equivalent are handled: the file manager,
// terminal, settings and personalization open the KibaOS apps or the native
// Settings window, and files, downloads and URLs go to xdg-open. Constructing
// this class registers it as Ash's global NewWindowDelegate.
class LumenNewWindowDelegate : public ash::NewWindowDelegate {
 public:
  LumenNewWindowDelegate();

  LumenNewWindowDelegate(const LumenNewWindowDelegate&) = delete;
  LumenNewWindowDelegate& operator=(const LumenNewWindowDelegate&) = delete;

  ~LumenNewWindowDelegate() override;

  // ash::NewWindowDelegate:
  void NewTab() override;
  void NewWindow(bool incognito, bool should_trigger_session_restore) override;
  void NewWindowForDetachingTab(
      aura::Window* source_window,
      const ui::OSExchangeData& drop_data,
      ash::NewWindowDelegate::NewWindowForDetachingTabCallback closure) override;
  void OpenUrl(const GURL& url,
               ash::NewWindowDelegate::OpenUrlFrom from,
               ash::NewWindowDelegate::Disposition disposition) override;
  void OpenCalculator() override;
  void OpenFileManager() override;
  void OpenDownloadsFolder(const AccountId& account_id) override;
  void OpenCrosh() override;
  void OpenDiagnostics() override;
  void OpenGetHelp() override;
  void RestoreTab(const AccountId& account_id) override;
  void ShowShortcutCustomizationApp() override;
  void ShowTaskManager(bool from_context_menu = false) override;
  void OpenFeedbackPage(
      ash::NewWindowDelegate::FeedbackSource source =
          ash::NewWindowDelegate::kFeedbackSourceAsh,
      const std::string& description_template = std::string()) override;
  void OpenPersonalizationHub() override;
  void OpenCaptivePortalSignin(const GURL& url) override;
  void OpenFile(const base::FilePath& file_path) override;
};

}  // namespace kibaos

#endif  // LUMEN_LUMEN_NEW_WINDOW_DELEGATE_H_
