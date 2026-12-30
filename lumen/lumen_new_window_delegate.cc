// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/lumen_new_window_delegate.h"

#include "base/functional/callback.h"

namespace kibaos {

LumenNewWindowDelegate::LumenNewWindowDelegate() = default;

LumenNewWindowDelegate::~LumenNewWindowDelegate() = default;

// LDE has no browser process, so browser-window actions do nothing.
void LumenNewWindowDelegate::NewTab() {}

void LumenNewWindowDelegate::NewWindow(bool, bool) {}

void LumenNewWindowDelegate::NewWindowForDetachingTab(
    aura::Window*,
    const ui::OSExchangeData&,
    ash::NewWindowDelegate::NewWindowForDetachingTabCallback) {}

void LumenNewWindowDelegate::OpenUrl(
    const GURL&,
    ash::NewWindowDelegate::OpenUrlFrom,
    ash::NewWindowDelegate::Disposition) {}

void LumenNewWindowDelegate::OpenCalculator() {}

void LumenNewWindowDelegate::OpenFileManager() {}

void LumenNewWindowDelegate::OpenDownloadsFolder(const AccountId&) {}

void LumenNewWindowDelegate::OpenCrosh() {}

void LumenNewWindowDelegate::OpenDiagnostics() {}

void LumenNewWindowDelegate::OpenGetHelp() {}

void LumenNewWindowDelegate::RestoreTab(const AccountId&) {}

void LumenNewWindowDelegate::ShowShortcutCustomizationApp() {}

void LumenNewWindowDelegate::ShowTaskManager(bool) {}

void LumenNewWindowDelegate::OpenFeedbackPage(
    ash::NewWindowDelegate::FeedbackSource,
    const std::string&) {}

void LumenNewWindowDelegate::OpenPersonalizationHub() {}

void LumenNewWindowDelegate::OpenCaptivePortalSignin(const GURL&) {}

void LumenNewWindowDelegate::OpenFile(const base::FilePath&) {}

}  // namespace kibaos
