// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/settings/sound_page.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

#include "base/functional/bind.h"
#include "base/strings/string_number_conversions.h"
#include "chromeos/ash/components/audio/cras_audio_handler.h"
#include "lumen/settings/settings_common.h"
#include "ui/gfx/geometry/size.h"
#include "ui/views/layout/box_layout_view.h"

namespace kibaos::settings {

SoundPage::SoundPage() = default;
SoundPage::~SoundPage() = default;

std::u16string SoundPage::Title() const {
  return u"Sound";
}

std::vector<std::u16string> SoundPage::Keywords() const {
  return {u"volume", u"mute", u"speaker", u"audio", u"loudness"};
}

void SoundPage::Build(views::View* parent) {
  const bool dark = IsDarkMode();
  auto* column = static_cast<views::BoxLayoutView*>(parent);
  auto* sound = AddCard(column, u"Sound");
  auto* volume_row = AddRow(sound, u"Output volume");
  volume_status_ = volume_row->AddChildView(std::make_unique<views::Label>());
  volume_status_->SetEnabledColor(MutedTextColor(dark));
  volume_status_->SetAutoColorReadabilityEnabled(false);

  volume_slider_ = sound->AddChildView(std::make_unique<views::Slider>(this));
  volume_slider_->SetAccessibleName(u"Output volume");
  volume_slider_->SetPreferredSize(gfx::Size(300, 36));
  volume_slider_->SetValueIndicatorRadius(8.0f);

  auto* mute_row = AddRow(sound, u"Mute output");
  mute_toggle_ = AddToggle(
      mute_row, u"Mute output",
      base::BindRepeating(&SoundPage::OnMuteToggle,
                          weak_factory_.GetWeakPtr()));
}

void SoundPage::Refresh() {
  if (!volume_slider_ || !mute_toggle_ || !volume_status_) {
    return;
  }
  ash::CrasAudioHandler* audio_handler = ash::CrasAudioHandler::Get();
  if (!audio_handler) {
    volume_slider_->SetEnabled(false);
    mute_toggle_->SetEnabled(false);
    volume_status_->SetText(u"Audio output is not available.");
    return;
  }

  const int volume = std::clamp(audio_handler->GetOutputVolumePercent(), 0, 100);
  updating_volume_ = true;
  volume_slider_->SetValue(volume / 100.0f);
  updating_volume_ = false;
  volume_status_->SetText(u"Output volume: " + base::NumberToString16(volume) +
                          u"%");
  mute_toggle_->SetIsOn(audio_handler->IsOutputMuted());
  mute_toggle_->SetEnabled(true);
  volume_slider_->SetEnabled(true);
}

void SoundPage::SliderValueChanged(views::Slider* /*sender*/,
                                   float value,
                                   float /*old_value*/,
                                   views::SliderChangeReason reason) {
  ash::CrasAudioHandler* audio_handler = ash::CrasAudioHandler::Get();
  if (reason != views::SliderChangeReason::kByUser || updating_volume_ ||
      !audio_handler) {
    return;
  }
  const int percent =
      static_cast<int>(std::lround(std::clamp(value, 0.0f, 1.0f) * 100.0f));
  audio_handler->SetOutputVolumePercent(percent);
  if (volume_status_) {
    volume_status_->SetText(u"Output volume: " +
                            base::NumberToString16(percent) + u"%");
  }
}

void SoundPage::OnMuteToggle() {
  ash::CrasAudioHandler* audio_handler = ash::CrasAudioHandler::Get();
  if (!audio_handler) {
    Refresh();
    return;
  }
  audio_handler->SetOutputMute(!audio_handler->IsOutputMuted());
  Refresh();
}

}  // namespace kibaos::settings
