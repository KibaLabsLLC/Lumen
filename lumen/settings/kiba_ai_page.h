// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_SETTINGS_KIBA_AI_PAGE_H_
#define LUMEN_SETTINGS_KIBA_AI_PAGE_H_

#include "ash/system/kibaos/kiba_assistant_bridge.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "lumen/settings/settings_page.h"
#include "ui/views/controls/button/label_button.h"
#include "ui/views/controls/button/toggle_button.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/box_layout_view.h"

namespace kibaos::settings {

// Kiba AI: the assistant state, the microphone mute switch and a Talk button.
// The page mirrors org.kibaos.Kiba1 through ash/system/kibaos bridge.
class KibaAiPage : public SettingsPage,
                   public ash::kibaos::KibaAssistantObserver {
 public:
  KibaAiPage();
  ~KibaAiPage() override;

  // SettingsPage:
  std::u16string Title() const override;
  std::u16string Subtitle() const override;
  std::vector<std::u16string> Keywords() const override;
  void Build(views::View* parent) override;
  void Refresh() override;
  void ApplyColors() override;

  // ash::kibaos::KibaAssistantObserver:
  void OnKibaAssistantChanged() override;

 private:
  void OnMuteToggle();
  void OnTalkPressed();

  raw_ptr<views::BoxLayoutView> card_ = nullptr;
  raw_ptr<views::Label> title_label_ = nullptr;
  raw_ptr<views::Label> row_label_ = nullptr;
  raw_ptr<views::Label> status_label_ = nullptr;
  raw_ptr<views::Label> mute_label_ = nullptr;
  raw_ptr<views::ToggleButton> mute_toggle_ = nullptr;
  raw_ptr<views::LabelButton> talk_button_ = nullptr;
  raw_ptr<views::Label> hint_label_ = nullptr;
  bool observing_ = false;
  base::WeakPtrFactory<KibaAiPage> weak_factory_{this};
};

}  // namespace kibaos::settings

#endif  // LUMEN_SETTINGS_KIBA_AI_PAGE_H_
