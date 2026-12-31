// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_SETTINGS_SETTINGS_PAGE_H_
#define LUMEN_SETTINGS_SETTINGS_PAGE_H_

#include <string>
#include <vector>

#include "ui/views/view.h"

namespace kibaos::settings {

// One page of the Settings window. The window owns the page objects and
// forwards platform changes to Refresh(). A page only builds its own cards and
// reads the live platform objects it shows.
class SettingsPage {
 public:
  SettingsPage() = default;
  virtual ~SettingsPage() = default;
  SettingsPage(const SettingsPage&) = delete;
  SettingsPage& operator=(const SettingsPage&) = delete;

  // The page title in the sidebar.
  virtual std::u16string Title() const = 0;

  // Extra words for the search box (for example other names people may type
  // for this page). It is not shown in the sidebar.
  virtual std::u16string Subtitle() const { return std::u16string(); }

  // Extra words that find this page in search. Never shown to the user.
  virtual std::vector<std::u16string> Keywords() const { return {}; }

  // Adds this page's cards to |parent|. Called once by the window.
  virtual void Build(views::View* parent) = 0;

  // Updates the page from the current system state.
  virtual void Refresh() = 0;

  // True when this page is the "Advanced" page. Advanced pages are listed
  // under the Advanced group in the sidebar.
  virtual bool IsAdvanced() const { return false; }

  // Updates the page colors after a light/dark color mode change. The default
  // does nothing; pages that read colors at Build time override it.
  virtual void ApplyColors() {}
};

}  // namespace kibaos::settings

#endif  // LUMEN_SETTINGS_SETTINGS_PAGE_H_
