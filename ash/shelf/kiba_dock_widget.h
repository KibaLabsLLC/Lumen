// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_SHELF_KIBA_DOCK_WIDGET_H_
#define ASH_SHELF_KIBA_DOCK_WIDGET_H_

#include "ash/ash_export.h"
#include "ash/public/cpp/session/session_observer.h"
#include "base/memory/raw_ptr.h"
#include "base/time/time.h"
#include "ui/aura/window_observer.h"
#include "ui/views/widget/widget.h"

namespace aura {
class Window;
}  // namespace aura

namespace ash {

// The KibaOS floating dock: a blue glass pill at the bottom centre of the
// desktop. It replaces the stock shelf surface while the Liquid Shell is on:
// launcher, Files, Firefox, Discord, Terminal, Spotify, Steam, a separator and
// Trash, with a blue running indicator under Terminal. Clicking an app icon
// starts that desktop app; Trash opens the trash folder in the Files app.
class ASH_EXPORT KibaDockWidget : public views::Widget,
                                  public SessionObserver,
                                  public aura::WindowObserver {
 public:
  explicit KibaDockWidget(aura::Window* container);
  KibaDockWidget(const KibaDockWidget&) = delete;
  KibaDockWidget& operator=(const KibaDockWidget&) = delete;
  ~KibaDockWidget() override;

  // SessionObserver:
  void OnSessionStateChanged(session_manager::SessionState state) override;

  // aura::WindowObserver:
  void OnWindowBoundsChanged(aura::Window* window,
                             const gfx::Rect& old_bounds,
                             const gfx::Rect& new_bounds,
                             ui::PropertyChangeReason reason) override;
  void OnWindowDestroying(aura::Window* window) override;

 private:
  void UpdateForSessionState();
  void PlaceDock();
  void OpenAppList(base::TimeTicks event_time_stamp);

  raw_ptr<aura::Window> container_ = nullptr;
  raw_ptr<aura::Window> root_window_ = nullptr;

  // Declared last, so the observation ends before the other members.
  ScopedSessionObserver session_observer_{this};
};

}  // namespace ash

#endif  // ASH_SHELF_KIBA_DOCK_WIDGET_H_
