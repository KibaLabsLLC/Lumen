// Copyright 2018 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_SHELF_SHELF_CONTROL_BUTTON_H_
#define ASH_SHELF_SHELF_CONTROL_BUTTON_H_

#include "ash/ash_export.h"
#include "ash/shelf/shelf_button.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/gfx/animation/slide_animation.h"
#include "ui/views/controls/button/button.h"

namespace ash {
class ShelfButtonDelegate;

// Base class for controls shown on the shelf that are not app shortcuts, such
// as the app list, back, and overflow buttons.
//
// These controls are the KibaOS navigation elements: each one paints an
// expressive highlight that eases in as the pointer arrives and contracts
// under a press, so the shelf answers the pointer before the click lands.
class ASH_EXPORT ShelfControlButton : public ShelfButton {
  METADATA_HEADER(ShelfControlButton, ShelfButton)

 public:
  ShelfControlButton(Shelf* shelf, ShelfButtonDelegate* shelf_button_delegate_);

  ShelfControlButton(const ShelfControlButton&) = delete;
  ShelfControlButton& operator=(const ShelfControlButton&) = delete;

  ~ShelfControlButton() override;

  // Get the center point of the button used to draw its background and ink
  // drops.
  gfx::PointF GetCenterPoint() const;

  const gfx::Rect& ideal_bounds() const { return ideal_bounds_; }

  void set_ideal_bounds(const gfx::Rect& bounds) { ideal_bounds_ = bounds; }

  // ShelfButton:
  gfx::Size CalculatePreferredSize(
      const views::SizeBounds& available_size) const override;

 protected:
  // views::Button:
  void StateChanged(ButtonState old_state) override;

  // views::View:
  void OnPaintBackground(gfx::Canvas* canvas) override;

 private:
  // Eases the highlight in on hover and out at rest. A press reads through the
  // button state instead, so it lands without waiting for the animation.
  // views::Button already repaints on every animation frame it delegates.
  gfx::SlideAnimation highlight_animation_{this};

  gfx::Rect ideal_bounds_;
};

}  // namespace ash

#endif  // ASH_SHELF_SHELF_CONTROL_BUTTON_H_
