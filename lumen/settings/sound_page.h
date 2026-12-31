// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_SETTINGS_SOUND_PAGE_H_
#define LUMEN_SETTINGS_SOUND_PAGE_H_

#include <cstdint>

#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "lumen/settings/settings_page.h"
#include "ui/views/controls/button/toggle_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/slider.h"
#include "ui/views/layout/box_layout_view.h"

namespace kibaos::settings {

// Sound: speaker volume and mute.
class SoundPage : public SettingsPage, public views::SliderListener {
 public:
  SoundPage();
  ~SoundPage() override;

  // SettingsPage:
  std::u16string Title() const override;
  std::vector<std::u16string> Keywords() const override;
  void Build(views::View* parent) override;
  void Refresh() override;
  void ApplyColors() override;

  // views::SliderListener:
  void SliderValueChanged(views::Slider* sender,
                          float value,
                          float old_value,
                          views::SliderChangeReason reason) override;

 private:
  void OnMuteToggle();

  raw_ptr<views::BoxLayoutView> card_ = nullptr;
  raw_ptr<views::Label> title_label_ = nullptr;
  raw_ptr<views::Label> volume_row_label_ = nullptr;
  raw_ptr<views::Label> mute_row_label_ = nullptr;
  raw_ptr<views::Slider> volume_slider_ = nullptr;
  raw_ptr<views::Label> volume_status_ = nullptr;
  raw_ptr<views::ToggleButton> mute_toggle_ = nullptr;
  raw_ptr<views::Label> sound_status_ = nullptr;
  bool updating_volume_ = false;
  base::WeakPtrFactory<SoundPage> weak_factory_{this};
};

}  // namespace kibaos::settings

#endif  // LUMEN_SETTINGS_SOUND_PAGE_H_
