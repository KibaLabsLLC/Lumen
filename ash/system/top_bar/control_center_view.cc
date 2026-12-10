// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/system/top_bar/control_center_view.h"

#include <memory>
#include <utility>

#include "ash/shelf/shelf.h"
#include "ash/strings/grit/ash_strings.h"
#include "ash/style/ash_color_id.h"
#include "ash/style/kibaos_theme.h"
#include "ash/style/liquid_glass.h"
#include "ash/system/brightness/unified_brightness_slider_controller.h"
#include "ash/system/unified/unified_slider_view.h"
#include "ash/system/unified/unified_system_tray_model.h"
#include "base/functional/callback.h"
#include "base/i18n/rtl.h"
#include "base/memory/scoped_refptr.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/chromeos/styles/cros_tokens_color_mappings.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/rounded_corners_f.h"
#include "ui/views/background.h"
#include "ui/views/controls/button/button.h"
#include "ui/views/controls/label.h"
#include "ui/views/layout/box_layout.h"

namespace ash {

ControlCenterView::ControlCenterView(Shelf* shelf,
                                     base::RepeatingClosure on_close)
    : on_close_(std::move(on_close)) {
  // The panel is the overlay layer of the glass stack: the KibaOS dialog color,
  // at the panel radius. The bubble around it is transparent, so this is the
  // only surface the control center paints.
  SetBackground(liquid::CreateLiquidGlassBackground(
      kColorAshKibaosDialogBackgroundColor,
      gfx::RoundedCornersF(kibaos::kPanelCornerRadius)));

  views::BoxLayout* layout = SetLayoutManager(std::make_unique<views::BoxLayout>(
      views::BoxLayout::Orientation::kVertical, gfx::Insets(16), 8));
  layout->set_cross_axis_alignment(
      views::BoxLayout::CrossAxisAlignment::kStretch);

  views::Label* title = AddChildView(std::make_unique<views::Label>(
      l10n_util::GetStringUTF16(IDS_ASH_LIQUID_CONTROL_CENTER)));
  // `gfx::ALIGN_LEFT` is a physical edge, so the title takes the start edge
  // itself: the right one when the UI runs right to left.
  title->SetHorizontalAlignment(base::i18n::IsRTL() ? gfx::ALIGN_RIGHT
                                                    : gfx::ALIGN_LEFT);
  title->SetEnabledColor(cros_tokens::kCrosSysOnSurface);

  // The volume slider is the Quick Settings view, so it keeps its icon, its
  // mute behaviour and its announcement; with kLiquidShell on, its slider is
  // the LiquidSlider.
  volume_controller_ = std::make_unique<UnifiedVolumeSliderController>(this);
  AddChildView(volume_controller_->CreateView());

  // The brightness view observes the tray model for the display brightness, so
  // the panel needs a model of its own: the shelf's one belongs to the status
  // area, which phase 5 removes.
  model_ = base::MakeRefCounted<UnifiedSystemTrayModel>(shelf);
  // The slider's button opens the display detailed view, which is part of a
  // later phase, so like the audio settings button it closes the panel instead
  // of leading nowhere.
  brightness_controller_ = std::make_unique<UnifiedBrightnessSliderController>(
      model_, views::Button::PressedCallback(on_close_));
  AddChildView(brightness_controller_->CreateView());
}

ControlCenterView::~ControlCenterView() = default;

void ControlCenterView::OnAudioSettingsButtonClicked() {
  // The audio detailed view is part of the later phases; for now the button
  // closes the panel instead of opening a view that does not exist yet.
  if (on_close_) {
    on_close_.Run();
  }
}

BEGIN_METADATA(ControlCenterView)
END_METADATA

}  // namespace ash
