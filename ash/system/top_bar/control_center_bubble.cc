// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/system/top_bar/control_center_bubble.h"

#include <memory>
#include <utility>

#include "ash/public/cpp/shell_window_ids.h"
#include "ash/shelf/shelf.h"
#include "ash/shell.h"
#include "ash/strings/grit/ash_strings.h"
#include "ash/style/kibaos_theme.h"
#include "ash/system/top_bar/control_center_view.h"
#include "ash/system/tray/tray_background_view.h"
#include "ui/aura/window.h"
#include "ui/base/l10n/l10n_util.h"
#include "ui/views/bubble/bubble_dialog_delegate_view.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"

namespace ash {

namespace {

// The width of the panel, in DIP: the Quick Settings menu is 372 wide
// (kWideTrayMenuWidth); the control center keeps a little less, so it reads as
// a panel and not as the old tray.
constexpr int kControlCenterWidth = 360;

// The tallest the panel may grow, in DIP. The anchor is at the top of the
// screen, so this keeps the panel clear of the shelf below it.
constexpr int kControlCenterMaxHeight = 560;

}  // namespace

ControlCenterBubble::ControlCenterBubble(views::View* anchor_view,
                                         Shelf* shelf,
                                         base::RepeatingClosure on_closed)
    : anchor_view_(anchor_view),
      shelf_(shelf),
      on_closed_(std::move(on_closed)) {}

ControlCenterBubble::~ControlCenterBubble() {
  // The panel holds the slider controllers, so remove it before the widget
  // goes away.
  if (bubble_view_) {
    bubble_view_->RemoveAllChildViews();
    bubble_view_->ResetDelegate();
    bubble_view_ = nullptr;
  }
  if (bubble_widget_) {
    bubble_widget_->RemoveObserver(this);
    bubble_widget_->Close();
    bubble_widget_ = nullptr;
  }
}

void ControlCenterBubble::Show() {
  if (bubble_widget_) {
    return;
  }
  DCHECK(anchor_view_);
  DCHECK(anchor_view_->GetWidget());

  TrayBubbleView::InitParams params;
  params.delegate = GetWeakPtr();
  params.parent_window = Shell::GetContainer(
      anchor_view_->GetWidget()->GetNativeWindow()->GetRootWindow(),
      kShellWindowId_ShelfBubbleContainer);
  params.anchor_view = anchor_view_;
  params.anchor_mode = TrayBubbleView::AnchorMode::kView;
  // The bar is not the status area, so the bubble must not take its position
  // rules from it.
  params.is_anchored_to_status_area = false;
  params.preferred_width = kControlCenterWidth;
  params.max_height = kControlCenterMaxHeight;
  params.close_on_deactivate = true;
  params.corner_radius = kibaos::kPanelCornerRadius;
  // The panel paints its own glass, so the bubble only supplies the arrow, the
  // shadow and the close-on-deactivate rule.
  params.translucent = true;
  params.has_shadow = true;

  bubble_view_ = new TrayBubbleView(params);
  bubble_view_->SetMaxHeight(kControlCenterMaxHeight);
  bubble_view_->AddChildView(
      std::make_unique<ControlCenterView>(shelf_, on_closed_));

  bubble_widget_ = views::BubbleDialogDelegateView::CreateBubble(bubble_view_);
  bubble_widget_->AddObserver(this);
  TrayBackgroundView::InitializeBubbleAnimations(bubble_widget_);
  bubble_view_->InitializeAndShowBubble();
}

void ControlCenterBubble::Close() {
  if (bubble_widget_) {
    bubble_widget_->Close();
  }
}

void ControlCenterBubble::BubbleViewDestroyed() {
  bubble_view_ = nullptr;
}

void ControlCenterBubble::HideBubble(const TrayBubbleView* bubble_view) {
  Close();
}

std::u16string ControlCenterBubble::GetAccessibleNameForBubble() {
  return l10n_util::GetStringUTF16(IDS_ASH_LIQUID_CONTROL_CENTER);
}

bool ControlCenterBubble::ShouldEnableExtraKeyboardAccessibility() {
  return false;
}

void ControlCenterBubble::OnWidgetClosing(views::Widget* widget) {
  // The view is destroyed with the widget; drop the pointer first.
  bubble_view_ = nullptr;
}

void ControlCenterBubble::OnWidgetDestroying(views::Widget* widget) {
  widget->RemoveObserver(this);
  bubble_view_ = nullptr;
  bubble_widget_ = nullptr;
  // The owner drops this object here; do not touch any member after this.
  if (on_closed_) {
    std::move(on_closed_).Run();
  }
}

}  // namespace ash
