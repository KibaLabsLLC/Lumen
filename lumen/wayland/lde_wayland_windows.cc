// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/wayland/lde_wayland_windows.h"

#include <string.h>

#include <memory>
#include <utility>

#include "base/logging.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "ui/aura/window.h"
#include "ui/base/models/image_model.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/views/controls/image_view.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"

namespace kibaos {

namespace {

// How far each new window is placed from the desktop's top-left corner, and how
// many steps before the pattern repeats.
constexpr int kCascadeOffsetDip = 32;
constexpr int kMaxCascadeSteps = 8;

}  // namespace

LdeWaylandWindows::LdeWaylandWindows() = default;

LdeWaylandWindows::~LdeWaylandWindows() {
  // The windows are parented into a shell container, so they go before the
  // shell does.
  for (auto& entry : windows_) {
    if (entry.second->widget) {
      entry.second->widget->CloseNow();
    }
  }
  windows_.clear();
}

void LdeWaylandWindows::Start(aura::Window* container) {
  container_ = container;
}

LdeWaylandWindows::SurfaceWindow* LdeWaylandWindows::GetOrCreate(
    uint32_t surface_id,
    const gfx::Size& size) {
  auto it = windows_.find(surface_id);
  if (it != windows_.end()) {
    return it->second.get();
  }
  if (!container_) {
    return nullptr;
  }

  // A client window: frameless (the client draws its own chrome, as a Wayland
  // toplevel does), owned by this class and parented into the shell container.
  views::Widget::InitParams params(
      views::Widget::InitParams::CLIENT_OWNS_WIDGET,
      views::Widget::InitParams::TYPE_WINDOW_FRAMELESS);
  params.parent = container_;
  params.name = "LdeWaylandWindow";
  params.remove_standard_frame = true;
  params.shadow_type = views::Widget::InitParams::ShadowType::kNone;

  auto window = std::make_unique<SurfaceWindow>();
  window->widget = std::make_unique<views::Widget>();
  window->widget->Init(std::move(params));

  auto image = std::make_unique<views::ImageView>();
  window->image = image.get();
  window->widget->SetContentsView(std::move(image));

  const gfx::Rect area = container_->GetBoundsInScreen();
  const int step = next_cascade_step_++ % kMaxCascadeSteps;
  window->widget->SetBounds(gfx::Rect(
      area.x() + step * kCascadeOffsetDip,
      area.y() + step * kCascadeOffsetDip, size.width(), size.height()));
  window->widget->ShowInactive();

  SurfaceWindow* result = window.get();
  windows_[surface_id] = std::move(window);
  return result;
}

void LdeWaylandWindows::OnSurfaceFrame(const LdeWaylandServer::Frame& frame) {
  if (frame.size.IsEmpty()) {
    return;
  }
  SurfaceWindow* window = GetOrCreate(frame.surface_id, frame.size);
  if (!window) {
    LOG(WARNING) << "No shell container for client surface " << frame.surface_id
                 << "; its window is not shown.";
    return;
  }

  // The pixels arrive as BGRA32 in the byte order Wayland defines for
  // ARGB8888/XRGB8888, which is exactly Skia's N32 on a little-endian machine.
  SkBitmap bitmap;
  bitmap.allocN32Pixels(frame.size.width(), frame.size.height(), frame.opaque);
  const size_t expected = bitmap.computeByteSize();
  if (expected != frame.pixels.size()) {
    LOG(ERROR) << "Client surface " << frame.surface_id << " sent "
               << frame.pixels.size() << " bytes for a " << frame.size.width()
               << "x" << frame.size.height() << " window; expected " << expected
               << ".";
    return;
  }
  memcpy(bitmap.getPixels(), frame.pixels.data(), frame.pixels.size());

  window->image->SetImage(
      ui::ImageModel::FromImageSkia(gfx::ImageSkia::CreateFrom1xBitmap(bitmap)));

  // The client owns the size of its window: it commits a buffer, and the window
  // takes that size.
  if (window->widget->GetWindowBoundsInScreen().size() != frame.size) {
    window->widget->SetSize(frame.size);
  }
}

void LdeWaylandWindows::OnSurfaceClosed(uint32_t surface_id) {
  auto it = windows_.find(surface_id);
  if (it == windows_.end()) {
    return;
  }
  if (it->second->widget) {
    it->second->widget->CloseNow();
  }
  windows_.erase(it);
}

}  // namespace kibaos
