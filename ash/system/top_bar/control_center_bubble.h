// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_SYSTEM_TOP_BAR_CONTROL_CENTER_BUBBLE_H_
#define ASH_SYSTEM_TOP_BAR_CONTROL_CENTER_BUBBLE_H_

#include <memory>
#include <string>

#include "ash/ash_export.h"
#include "ash/system/tray/tray_bubble_view.h"
#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "ui/views/widget/widget_observer.h"

namespace ash {

class Shelf;

// The bubble of the control center, anchored to the top bar button.
//
// It exists only while it is open: the top bar creates it on the first open and
// deletes it when the bubble closes, so the panel and its sliders cost nothing
// while the control center is shut. The panel paints its own glass background
// (ash/style/liquid_glass.h), so the bubble is translucent and only adds the
// arrow, the shadow and the close-on-deactivate behaviour.
class ASH_EXPORT ControlCenterBubble : public TrayBubbleView::Delegate,
                                       public views::WidgetObserver {
 public:
  // |on_closed| runs after the bubble is gone, so the owner can drop this
  // object.
  ControlCenterBubble(views::View* anchor_view,
                      Shelf* shelf,
                      base::RepeatingClosure on_closed);
  ControlCenterBubble(const ControlCenterBubble&) = delete;
  ControlCenterBubble& operator=(const ControlCenterBubble&) = delete;
  ~ControlCenterBubble() override;

  void Show();
  bool IsShown() const { return bubble_widget_ != nullptr; }
  void Close();

  // TrayBubbleView::Delegate:
  void BubbleViewDestroyed() override;
  void HideBubble(const TrayBubbleView* bubble_view) override;
  std::u16string GetAccessibleNameForBubble() override;
  bool ShouldEnableExtraKeyboardAccessibility() override;

  // views::WidgetObserver:
  void OnWidgetClosing(views::Widget* widget) override;
  void OnWidgetDestroying(views::Widget* widget) override;

 private:
  raw_ptr<views::View> anchor_view_;
  raw_ptr<Shelf> shelf_;
  base::RepeatingClosure on_closed_;

  // Owned by the widget it was created for.
  raw_ptr<TrayBubbleView> bubble_view_ = nullptr;
  raw_ptr<views::Widget> bubble_widget_ = nullptr;
};

}  // namespace ash

#endif  // ASH_SYSTEM_TOP_BAR_CONTROL_CENTER_BUBBLE_H_
