// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_STYLE_LIQUID_SLIDER_H_
#define ASH_STYLE_LIQUID_SLIDER_H_

#include "ash/style/liquid_physics.h"
#include "ash/system/unified/quick_settings_slider.h"
#include "base/memory/raw_ptr.h"
#include "base/time/time.h"
#include "ui/compositor/compositor_animation_observer.h"
#include "ui/views/controls/slider.h"

namespace gfx {
class Animation;
}  // namespace gfx

namespace ui {
class Compositor;
class GestureEvent;
class MouseEvent;
}  // namespace ui

namespace ash {

// A Quick Settings slider whose tube is filled with simulated water.
//
// The value, the range, the accessible value and the SliderListener calls stay
// in views::Slider, so this is a drop-in replacement for QuickSettingsSlider:
// the same styles, the same colour roles and the same announcements. Only the
// paint and the pointer mapping are replaced. The handle follows the pointer on
// the spring in liquid::LiquidPhysics, and its acceleration drives the slosh of
// the liquid. The animation observer runs only while the water moves.
//
// Keyboard and accessibility actions keep the Slider implementation: they call
// Slider::SetValueInternal() with kByUser, and AnimationProgressed() moves the
// liquid target to the new value, so the water reacts to keys exactly as it
// reacts to a drag.
class LiquidSlider : public QuickSettingsSlider,
                     public ui::CompositorAnimationObserver {
  METADATA_HEADER(LiquidSlider, QuickSettingsSlider)

 public:
  explicit LiquidSlider(views::SliderListener* listener,
                        Style slider_style = Style::kDefault);
  LiquidSlider(const LiquidSlider&) = delete;
  LiquidSlider& operator=(const LiquidSlider&) = delete;
  ~LiquidSlider() override;

  // ui::CompositorAnimationObserver:
  void OnAnimationStep(base::TimeTicks timestamp) override;
  void OnCompositingShuttingDown(ui::Compositor* compositor) override;

 private:
  // views::Slider:
  void AnimationProgressed(const gfx::Animation* animation) override;
  void AnimationEnded(const gfx::Animation* animation) override;

  // views::View:
  void OnPaint(gfx::Canvas* canvas) override;
  void OnBoundsChanged(const gfx::Rect& previous_bounds) override;
  bool OnMousePressed(const ui::MouseEvent& event) override;
  bool OnMouseDragged(const ui::MouseEvent& event) override;
  void OnMouseReleased(const ui::MouseEvent& event) override;
  void OnMouseCaptureLost() override;
  void OnGestureEvent(ui::GestureEvent* event) override;
  void AddedToWidget() override;
  void RemovedFromWidget() override;

  // True when the slider is taller than it is wide: the track runs bottom to
  // top and the value grows upward.
  bool IsVertical() const;
  // The distance from each end of the track to the handle's centre at rest.
  double TrackPad() const;
  // Copies the current size into the simulation.
  void SyncTrack();
  // Points the handle at the current value, optionally jumping there.
  void SyncTargetFromValue(bool snap);
  // Maps a pointer position in view coordinates to a liquid position and a
  // value. |timestamp| is the event time, used for the drag speed.
  void UpdateFromPointer(const gfx::Point& location, base::TimeTicks timestamp);
  // Presses or releases the simulation and remembers whether a drag is open,
  // so a release or a lost capture ends it exactly once. The thumb highlight is
  // not set here: `OnSliderDragStarted()` and `OnSliderDragEnded()` own it, as
  // in Slider.
  void SetDragging(bool dragging);
  // Ends an open drag, if any, and notifies the listener.
  void EndDrag();
  // Starts and stops the frame observer. Reduced motion snaps instead.
  void StartTicking();
  void StopTicking();

  liquid::LiquidPhysics physics_;

  raw_ptr<ui::Compositor> compositor_ = nullptr;
  bool observing_compositor_ = false;
  bool dragging_ = false;
  base::TimeTicks last_frame_;
  base::TimeTicks last_pointer_time_;
};

}  // namespace ash

#endif  // ASH_STYLE_LIQUID_SLIDER_H_
