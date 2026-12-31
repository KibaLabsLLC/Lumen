// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_SETTINGS_NOTIFICATIONS_PAGE_H_
#define LUMEN_SETTINGS_NOTIFICATIONS_PAGE_H_

#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "lumen/settings/settings_page.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/views/controls/button/toggle_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/box_layout_view.h"

namespace kibaos::settings {

class DndGlyphView;

// Notifications: Do Not Disturb and what the current state means.
class NotificationsPage : public SettingsPage {
 public:
  NotificationsPage();
  ~NotificationsPage() override;

  // SettingsPage:
  std::u16string Title() const override;
  std::vector<std::u16string> Keywords() const override;
  void Build(views::View* parent) override;
  void Refresh() override;
  void ApplyColors() override;

 private:
  void OnDndToggle();

  raw_ptr<views::BoxLayoutView> card_ = nullptr;
  raw_ptr<views::Label> title_label_ = nullptr;
  raw_ptr<views::Label> row_title_label_ = nullptr;
  raw_ptr<views::Label> row_subtitle_label_ = nullptr;
  raw_ptr<views::ToggleButton> dnd_toggle_ = nullptr;
  raw_ptr<views::Label> status_label_ = nullptr;
  raw_ptr<DndGlyphView> glyph_ref_ = nullptr;
  // Preloaded in Build() so no paint ever reads the icon themes from disk.
  gfx::ImageSkia dnd_icon_;
  base::WeakPtrFactory<NotificationsPage> weak_factory_{this};
};

}  // namespace kibaos::settings

#endif  // LUMEN_SETTINGS_NOTIFICATIONS_PAGE_H_
