// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_KIBAOS_WIDGETS_H_
#define LUMEN_KIBAOS_WIDGETS_H_

#include <memory>

#include "base/memory/raw_ptr.h"
#include "ui/aura/window_observer.h"

namespace aura {
class Window;
}

namespace views {
class Widget;
}

namespace kibaos {

// The desktop widgets: KibaOS surfaces that sit on the wallpaper, under the
// desk containers, so app windows cover them the way they cover the wallpaper.
//
// A widget is a frameless, non-activatable Views window parented to
// kShellWindowId_WallpaperContainer (created in ash/wm/root_window_controller.cc
// above the wallpaper window). It takes the base surface layer of the KibaOS
// surface model - the alpha and backdrop blur of ui/aura/kibaos_window_effects.h
// and the fill of ash/style/kibaos_theme.h - so it reads as the same glass as a
// window rather than as a second, unrelated material.
//
// The shell owns one of these for its whole lifetime and destroys it before
// ash::Shell::DeleteInstance(), because the widget's window is parented into a
// shell container.
class KibaWidgets : public aura::WindowObserver {
 public:
  KibaWidgets();
  ~KibaWidgets();

  KibaWidgets(const KibaWidgets&) = delete;
  KibaWidgets& operator=(const KibaWidgets&) = delete;

  // Creates the clock widget under |wallpaper_container| and shows it.
  // |wallpaper_container| must outlive this object.
  void Start(aura::Window* wallpaper_container);

  // aura::WindowObserver: the wallpaper container is the desktop rectangle, so
  // a display resolution change or a root resize moves the clock with it.
  void OnWindowBoundsChanged(aura::Window* window,
                             const gfx::Rect& old_bounds,
                             const gfx::Rect& new_bounds,
                             ui::PropertyChangeReason reason) override;
  void OnWindowDestroying(aura::Window* window) override;

 private:
  // Places the clock widget in the top-right corner of the desktop.
  void PlaceClock();

  std::unique_ptr<views::Widget> clock_widget_;
  raw_ptr<aura::Window> wallpaper_container_ = nullptr;
};

}  // namespace kibaos

#endif  // LUMEN_KIBAOS_WIDGETS_H_
