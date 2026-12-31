// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_SYSTEM_DYNAMIC_ISLAND_DYNAMIC_ISLAND_WIDGET_H_
#define ASH_SYSTEM_DYNAMIC_ISLAND_DYNAMIC_ISLAND_WIDGET_H_

#include "ash/public/cpp/session/session_observer.h"
#include "ash/style/liquid_physics.h"
#include "ash/system/dynamic_island/dynamic_island_model.h"
#include "base/memory/raw_ptr.h"
#include "base/time/time.h"
#include "ui/compositor/compositor_animation_observer.h"
#include "ui/views/widget/widget.h"

namespace aura {
class Window;
}  // namespace aura

namespace gfx {
class Rect;
}  // namespace gfx

namespace ui {
class Compositor;
}  // namespace ui

namespace ash {

class DynamicIslandView;

// The KibaOS dynamic island: a glass pill at the top centre of the primary
// display, inside the top bar. It rests as a compact pill and opens to a wider
// card while an activity from DynamicIslandModel is current.
//
// The widget resizes itself rather than drawing a wide transparent frame, so
// the area around the pill still takes clicks: there is no dead strip over the
// top bar's middle. The size moves on a real damped spring, which is what the
// rest of the Liquid Shell uses: interrupting it (a new activity while the
// pill is moving) keeps the position and the velocity, so the pill flows from
// where it is instead of restarting. The default spring is critically damped
// (no bounce). The pill's corners stay round because the radius is always half
// the height.
//
// Like the top bar, the island belongs to a user session and hides outside one.
class DynamicIslandWidget : public views::Widget,
                            public ui::CompositorAnimationObserver,
                            public SessionObserver,
                            public DynamicIslandModel::Observer {
 public:
  DynamicIslandWidget(aura::Window* container, DynamicIslandModel* model);
  DynamicIslandWidget(const DynamicIslandWidget&) = delete;
  DynamicIslandWidget& operator=(const DynamicIslandWidget&) = delete;
  ~DynamicIslandWidget() override;

  // ui::CompositorAnimationObserver:
  void OnAnimationStep(base::TimeTicks timestamp) override;
  void OnCompositingShuttingDown(ui::Compositor* compositor) override;

  // SessionObserver:
  void OnSessionStateChanged(session_manager::SessionState state) override;

  // DynamicIslandModel::Observer:
  void OnIslandActivityChanged() override;
  void OnIslandActivityEnded() override;

 private:
  // Shows the island in a user session and hides it outside one.
  void UpdateForSessionState();
  // Moves toward the open state (|expanded|) or the compact state.
  void SetExpanded(bool expanded);
  // Starts and stops the frame observer. Reduced motion snaps instead.
  void StartAnimation();
  void StopAnimation();
  // The widget bounds when the island is at |progress|: 0 compact, 1 open.
  gfx::Rect BoundsForProgress(double progress) const;
  void ApplyProgress();

  raw_ptr<aura::Window> root_window_ = nullptr;
  raw_ptr<DynamicIslandModel> model_ = nullptr;
  raw_ptr<DynamicIslandView> view_ = nullptr;

  raw_ptr<ui::Compositor> compositor_ = nullptr;
  bool observing_compositor_ = false;
  // Seconds since the previous frame; the first frame uses one display frame.
  base::TimeTicks last_frame_;
  // The pill's open amount from 0 (compact) to 1 (open). Retargeting keeps the
  // position and the velocity, so the motion is interruptible.
  liquid::Spring spring_{liquid::kSettleSpring};

  // Declared last, so the observation ends before the other members.
  ScopedSessionObserver session_observer_{this};
};

}  // namespace ash

#endif  // ASH_SYSTEM_DYNAMIC_ISLAND_DYNAMIC_ISLAND_WIDGET_H_
