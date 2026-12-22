// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/kibaos_widgets.h"

#include <algorithm>
#include <iterator>
#include <memory>
#include <utility>

#include "ash/style/kibaos_theme.h"
#include "base/check.h"
#include "cc/paint/paint_flags.h"
#include "lumen/kibaos_desktop_menu.h"
#include "third_party/skia/include/core/SkColor.h"
#include "third_party/skia/include/core/SkPathBuilder.h"
#include "ui/aura/window.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"

namespace kibaos {

namespace {

// The emblem's geometry, in DIP. The circle fills the widget; the K mark is
// drawn from a 190 x 190 design space and scaled to the widget's size.
constexpr int kLogoSizeDip = 190;

// The KibaOS K: a slanted left stem with the two arms of the letter, all in
// Kiba Blue. The points are in the 190 x 190 design space.
constexpr float kLogoStem[] = {
    60.0f, 44.0f, 84.0f, 44.0f, 116.0f, 146.0f, 92.0f, 146.0f,
};
constexpr float kLogoUpperArm[] = {
    96.0f, 92.0f, 130.0f, 44.0f, 151.0f, 44.0f, 119.0f, 94.0f,
};
constexpr float kLogoLowerArm[] = {
    103.0f, 92.0f, 151.0f, 146.0f, 125.0f, 146.0f, 92.0f, 109.0f,
};

void AddPolygon(SkPathBuilder* path,
                const float* points,
                size_t point_count,
                const gfx::PointF& center,
                float scale) {
  for (size_t i = 0; i < point_count; ++i) {
    const float x =
        center.x() + (points[2 * i] - kLogoSizeDip / 2.0f) * scale;
    const float y =
        center.y() + (points[2 * i + 1] - kLogoSizeDip / 2.0f) * scale;
    if (i == 0) {
      path->moveTo(x, y);
    } else {
      path->lineTo(x, y);
    }
  }
  path->close();
}

// The desktop logo: a light blue-white circle with a pale rim and the KibaOS K
// mark in its center. It has no background or surface layer of its own, so the
// wallpaper shows through the translucent fill.
class KibaLogoView : public views::View {
 public:
  KibaLogoView() {
    SetCanProcessEventsWithinSubtree(false);
    SetPreferredSize(gfx::Size(kLogoSizeDip, kLogoSizeDip));
  }

  KibaLogoView(const KibaLogoView&) = delete;
  KibaLogoView& operator=(const KibaLogoView&) = delete;

  ~KibaLogoView() override = default;

  // views::View:
  void OnPaint(gfx::Canvas* canvas) override {
    if (width() <= 0 || height() <= 0) {
      return;
    }

    const gfx::PointF center(width() / 2.0f, height() / 2.0f);
    const float scale = std::min(width(), height()) / float{kLogoSizeDip};
    const float radius = std::min(width(), height()) / 2.0f - 1.0f;

    cc::PaintFlags circle_flags;
    circle_flags.setAntiAlias(true);
    circle_flags.setStyle(cc::PaintFlags::kFill_Style);
    circle_flags.setColor(ash::kibaos::kMockupLogoCircle);
    canvas->DrawCircle(center, radius, circle_flags);

    cc::PaintFlags rim_flags;
    rim_flags.setAntiAlias(true);
    rim_flags.setStyle(cc::PaintFlags::kStroke_Style);
    rim_flags.setStrokeWidth(1.5f);
    rim_flags.setColor(SkColorSetARGB(0x80, 0xFF, 0xFF, 0xFF));
    canvas->DrawCircle(center, radius - 0.75f, rim_flags);

    cc::PaintFlags mark_flags;
    mark_flags.setAntiAlias(true);
    mark_flags.setStyle(cc::PaintFlags::kFill_Style);
    mark_flags.setColor(ash::kibaos::kPrimary);

    SkPathBuilder stem;
    AddPolygon(&stem, kLogoStem, std::size(kLogoStem), center, scale);
    canvas->DrawPath(stem.detach(), mark_flags);

    SkPathBuilder upper_arm;
    AddPolygon(&upper_arm, kLogoUpperArm, std::size(kLogoUpperArm), center,
               scale);
    canvas->DrawPath(upper_arm.detach(), mark_flags);

    SkPathBuilder lower_arm;
    AddPolygon(&lower_arm, kLogoLowerArm, std::size(kLogoLowerArm), center,
               scale);
    canvas->DrawPath(lower_arm.detach(), mark_flags);
  }
};

}  // namespace

KibaWidgets::KibaWidgets() = default;

KibaWidgets::~KibaWidgets() {
  if (desktop_menu_) {
    desktop_menu_->Detach();
    desktop_menu_.reset();
  }
  if (wallpaper_container_) {
    wallpaper_container_->RemoveObserver(this);
  }
  if (logo_widget_) {
    logo_widget_->CloseNow();
  }
}

void KibaWidgets::Start(aura::Window* wallpaper_container) {
  CHECK(wallpaper_container);
  CHECK(!wallpaper_container_);
  wallpaper_container_ = wallpaper_container;
  wallpaper_container_->AddObserver(this);

  // Furniture, not a window: frameless, no shadow, never activated, and
  // transparent around the painted circle.
  views::Widget::InitParams params(
      views::Widget::InitParams::CLIENT_OWNS_WIDGET,
      views::Widget::InitParams::TYPE_WINDOW_FRAMELESS);
  params.parent = wallpaper_container;
  params.name = "KibaLogoWidget";
  params.opacity = views::Widget::InitParams::WindowOpacity::kTranslucent;
  params.shadow_type = views::Widget::InitParams::ShadowType::kNone;
  params.activatable = views::Widget::InitParams::Activatable::kNo;

  logo_widget_ = std::make_unique<views::Widget>();
  logo_widget_->Init(std::move(params));
  logo_widget_->SetContentsView(std::make_unique<KibaLogoView>());
  // The logo is decoration: pointers pass straight through it to whatever is
  // behind. The view paints the circle itself, so no surface style is applied.
  logo_widget_->GetNativeWindow()->SetEventTargetingPolicy(
      aura::EventTargetingPolicy::kNone);
  logo_widget_->GetContentsView()->SetCanProcessEventsWithinSubtree(false);

  PlaceLogo();
  logo_widget_->ShowInactive();

  // The desktop context menu listens on the wallpaper container only, so a
  // right-click on an app window or on the Quick Settings panel is untouched.
  desktop_menu_ = std::make_unique<DesktopContextMenu>(logo_widget_.get());
  desktop_menu_->Attach(wallpaper_container_);
}

void KibaWidgets::OnWindowBoundsChanged(aura::Window* window,
                                        const gfx::Rect&,
                                        const gfx::Rect&,
                                        ui::PropertyChangeReason) {
  if (window == wallpaper_container_) {
    PlaceLogo();
  }
}

void KibaWidgets::OnWindowDestroying(aura::Window* window) {
  // The window removes its observers after OnWindowDestroying returns, so the
  // pointer only has to stop being used; removing it again would be too late.
  if (window == wallpaper_container_) {
    if (desktop_menu_) {
      desktop_menu_->Detach();
      desktop_menu_.reset();
    }
    wallpaper_container_ = nullptr;
  }
}

void KibaWidgets::PlaceLogo() {
  if (!logo_widget_ || !wallpaper_container_) {
    return;
  }
  // The wallpaper container spans the display, so its bounds are the desktop
  // rectangle: center the emblem on it.
  const gfx::Rect area = wallpaper_container_->GetBoundsInScreen();
  const gfx::Point center = area.CenterPoint();
  const gfx::Size size(kLogoSizeDip, kLogoSizeDip);
  logo_widget_->SetBounds(gfx::Rect(
      gfx::Point(center.x() - size.width() / 2,
                 center.y() - size.height() / 2),
      size));
}

}  // namespace kibaos
