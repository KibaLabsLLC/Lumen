// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/lumen_new_window_delegate.h"

namespace kibaos {

LumenNewWindowDelegate::LumenNewWindowDelegate() = default;

LumenNewWindowDelegate::~LumenNewWindowDelegate() = default;

// LDE has no browser process, so browser-window actions do nothing.
void LumenNewWindowDelegate::NewTab() {}

void LumenNewWindowDelegate::NewWindow(bool incognito,
                                       bool should_trigger_session_restore) {}

void LumenNewWindowDelegate::NewWindowForDetachingTab(
    aura::Window* source_window,
    const ui::OSExchangeData& drop_data,
    NewWindowForDetachingTabCallback closure) {}

void LumenNewWindowDelegate::OpenUrl(const GURL& url,
                                     OpenUrlFrom from,
                                     Disposition disposition) {}

void LumenNewWindowDelegate::OpenCalculator() {}

void LumenNewWindowDelegate::OpenFileManager() {}

void LumenNewWindowDelegate::OpenDownloadsFolder(const AccountId& account_id) {}

void LumenNewWindowDelegate::OpenCrosh() {}

void LumenNewWindowDelegate::OpenDiagnostics() {}

void LumenNewWindowDelegate::OpenGetHelp() {}

void LumenNewWindowDelegate::RestoreTab(const AccountId& account_id) {}

void LumenNewWindowDelegate::ShowShortcutCustomizationApp() {}

void LumenNewWindowDelegate::ShowTaskManager(bool from_context_menu) {}

void LumenNewWindowDelegate::OpenFeedbackPage(
    FeedbackSource source,
    const std::string& description_template) {}

void LumenNewWindowDelegate::OpenPersonalizationHub() {}

void LumenNewWindowDelegate::OpenCaptivePortalSignin(const GURL& url) {}

void LumenNewWindowDelegate::OpenFile(const base::FilePath& file_path) {}

}  // namespace kibaos
