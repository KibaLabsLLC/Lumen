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
#include "base/strings/utf_string_conversions.h"
#include "chromeos/ash/components/audio/audio_device.h"
#include "chromeos/ash/components/audio/cras_audio_handler.h"
#include "ash/style/switch.h"
#include "lumen/settings/settings_common.h"
#include "ui/gfx/geometry/size.h"
#include "ui/views/background.h"
#include "ui/views/layout/box_layout_view.h"

namespace kibaos::settings {

namespace {

// The status line next to the Volume row: the percent, plus "(muted)" when
// the speaker is muted so the state is easy to see.
std::u16string VolumeText(int percent, bool muted) {
  std::u16string text =
      u"Volume: " + base::NumberToString16(percent) + u"%";
  if (muted) {
    text += u" (muted)";
  }
  return text;
}

}  // namespace

SoundPage::SoundPage() = default;
SoundPage::~SoundPage() = default;

std::u16string SoundPage::Title() const {
  return u"Sound";
}

std::vector<std::u16string> SoundPage::Keywords() const {
  return {u"volume", u"mute", u"speaker", u"audio", u"headphones", u"sound"};
}

void SoundPage::Build(views::View* parent) {
  const bool dark = IsDarkMode();
  auto* column = static_cast<views::BoxLayoutView*>(parent);
  auto* sound = AddCard(column, u"Sound");
  card_ = sound;
  if (!sound->children().empty()) {
    title_label_ = static_cast<views::Label*>(sound->children().front().get());
  }

  auto* volume_row = AddRow(sound, u"Volume");
  if (!volume_row->children().empty()) {
    volume_row_label_ =
        static_cast<views::Label*>(volume_row->children().front().get());
  }
  volume_status_ = volume_row->AddChildView(std::make_unique<views::Label>());
  volume_status_->SetEnabledColor(MutedTextColor(dark));
  volume_status_->SetAutoColorReadabilityEnabled(false);

  volume_slider_ = sound->AddChildView(std::make_unique<views::Slider>(this));
  volume_slider_->SetAccessibleName(u"Volume");
  volume_slider_->SetPreferredSize(gfx::Size(300, 36));
  volume_slider_->SetValueIndicatorRadius(8.0f);

  auto* mute_row = AddRow(sound, u"Mute");
  if (!mute_row->children().empty()) {
    mute_row_label_ =
        static_cast<views::Label*>(mute_row->children().front().get());
  }
  mute_toggle_ = AddToggle(
      mute_row, u"Mute",
      base::BindRepeating(&SoundPage::OnMuteToggle,
                          weak_factory_.GetWeakPtr()));

  sound_status_ = AddStatusLabel(sound, u"Checking sound…");
}

void SoundPage::Refresh() {
  if (!volume_slider_ || !mute_toggle_ || !volume_status_ || !sound_status_) {
    return;
  }
  ash::CrasAudioHandler* audio_handler = ash::CrasAudioHandler::Get();

  // A handler alone is not enough: with no active speaker there is nothing to
  // control, so tell the user what to do next instead of showing dead
  // controls.
  ash::AudioDevice output_device;
  const bool has_output =
      audio_handler && audio_handler->GetPrimaryActiveOutputDevice(
                            &output_device);
  if (!has_output) {
    volume_slider_->SetEnabled(false);
    mute_toggle_->SetEnabled(false);
    volume_status_->SetText(u"—");
    sound_status_->SetText(
        u"No speaker was found. Connect a speaker or headphones, then try "
        u"again.");
    return;
  }

  const bool muted = audio_handler->IsOutputMuted();
  const int volume =
      std::clamp(audio_handler->GetOutputVolumePercent(), 0, 100);
  updating_volume_ = true;
  volume_slider_->SetValue(volume / 100.0f);
  updating_volume_ = false;
  volume_status_->SetText(VolumeText(volume, muted));
  mute_toggle_->SetIsOn(muted);
  mute_toggle_->SetEnabled(true);
  volume_slider_->SetEnabled(true);

  if (muted) {
    sound_status_->SetText(
        u"Sound is muted. Turn off Mute to hear apps and alerts.");
  } else if (volume == 0) {
    sound_status_->SetText(
        u"Volume is at zero. Move the Volume slider to hear apps and alerts.");
  } else if (!output_device.display_name.empty()) {
    sound_status_->SetText(
        u"Apps and alerts play through " +
        base::UTF8ToUTF16(output_device.display_name) + u".");
  } else {
    // device_name can be a raw technical id, so it is never shown.
    sound_status_->SetText(u"Sound is playing.");
  }
}

void SoundPage::ApplyColors() {
  const bool dark = IsDarkMode();
  if (card_) {
    card_->SetBackground(
        views::CreateRoundedRectBackground(CardColor(dark), kCardRadius));
  }
  if (title_label_) {
    title_label_->SetEnabledColor(TextColor(dark));
  }
  if (volume_row_label_) {
    volume_row_label_->SetEnabledColor(TextColor(dark));
  }
  if (mute_row_label_) {
    mute_row_label_->SetEnabledColor(TextColor(dark));
  }
  if (volume_status_) {
    volume_status_->SetEnabledColor(MutedTextColor(dark));
  }
  if (sound_status_) {
    sound_status_->SetEnabledColor(MutedTextColor(dark));
  }
  if (mute_toggle_) {
    mute_toggle_->SetTrackOffColor(ControlOffColor(dark));
  }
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
    volume_status_->SetText(VolumeText(percent, audio_handler->IsOutputMuted()));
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
