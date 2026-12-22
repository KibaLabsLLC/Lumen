// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/wayland/lde_wayland_windows.h"

#include <string.h>

#include <memory>
#include <utility>

#include "ash/public/cpp/shelf_types.h"
#include "ash/public/cpp/window_properties.h"
#include "base/logging.h"
#include "base/strings/utf_string_conversions.h"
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

// The same limits lde_dmabuf.cc puts on a client image (16384 per side and
// 256 MiB in total). A frame that breaks them is refused before it can make
// the UI thread allocate that memory.
constexpr int kMaxFrameDimension = 16384;
constexpr uint64_t kMaxFrameBytes = 256ull * 1024 * 1024;

}  // namespace

LdeWaylandWindows::LdeWaylandWindows() = default;

LdeWaylandWindows::~LdeWaylandWindows() {
  if (container_) {
    container_->RemoveObserver(this);
  }
  // The windows are parented into a shell container, so they go before the
  // shell does.
  CloseAllWindows();
}

void LdeWaylandWindows::Start(aura::Window* container) {
  if (container_ == container) {
    return;
  }
  if (container_) {
    container_->RemoveObserver(this);
  }
  container_ = container;
  if (container_) {
    container_->AddObserver(this);
  }
}

void LdeWaylandWindows::OnWindowDestroying(aura::Window* window) {
  if (window == container_) {
    // The desk container (or the shell) is going away, and its child windows
    // with it. Stop using it here; each SurfaceWindow sees its closed widget on
    // its next frame or when the client drops the surface. The observer is
    // removed with the container window; there is nothing left to detach.
    container_ = nullptr;
  }
}

void LdeWaylandWindows::CloseWindow(SurfaceWindow* window) {
  window->closed = true;
  window->image = nullptr;
  if (window->widget) {
    // The shell may already have closed the widget (the user closed it);
    // CloseNow() then DCHECKs on a torn-down native window.
    if (!window->widget->IsClosed()) {
      window->widget->CloseNow();
    }
    window->widget.reset();
  }
}

void LdeWaylandWindows::CloseAllWindows() {
  // CloseNow can call back into the shell, so take the map away first: a frame
  // or close that arrives during teardown then finds no windows.
  auto windows = std::move(windows_);
  windows_.clear();
  for (auto& entry : windows) {
    CloseWindow(entry.second.get());
  }
}

LdeWaylandWindows::SurfaceWindow* LdeWaylandWindows::GetOrCreate(
    uint32_t surface_id,
    const gfx::Size& size) {
  auto it = windows_.find(surface_id);
  if (it != windows_.end()) {
    SurfaceWindow* existing = it->second.get();
    if (!existing->closed && existing->widget &&
        (existing->widget->IsClosed() ||
         !existing->widget->GetNativeWindow())) {
      // The shell closed the window (the user closed it, or its container went
      // away) while the client still has the surface. The Widget survives with
      // CLIENT_OWNS_WIDGET, but its native window is gone: painting into it
      // would show nothing, so drop it and ignore the surface until the client
      // closes it.
      LOG(INFO) << "The desktop closed the window of client surface "
                << surface_id
                << "; later frames are ignored until the client closes it.";
      CloseWindow(existing);
    }
    return existing;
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

  window->image =
      window->widget->SetContentsView(std::make_unique<views::ImageView>());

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

void LdeWaylandWindows::ApplyMetadata(SurfaceWindow* window,
                                      const LdeWaylandServer::Frame& frame) {
  if (!window || window->closed || !window->widget) {
    return;
  }
  aura::Window* native_window = window->widget->GetNativeWindow();
  if (!native_window) {
    return;
  }
  // The client's toplevel metadata titles the Aura window and lets the dock
  // match it to an app. Both are updated only when they change, so repeating
  // frames do not send extra window notifications.
  if (!frame.app_id.empty()) {
    const std::string* current_app_id =
        native_window->GetProperty(ash::kAppIDKey);
    if (!current_app_id || *current_app_id != frame.app_id) {
      native_window->SetProperty(ash::kAppIDKey, frame.app_id);
      native_window->SetProperty(ash::kShelfIDKey,
                                 ash::ShelfID(frame.app_id).Serialize());
    }
  }
  const std::u16string title =
      base::UTF8ToUTF16(frame.title.empty() ? frame.app_id : frame.title);
  if (!title.empty() && native_window->GetTitle() != title) {
    native_window->SetTitle(title);
  }
}

void LdeWaylandWindows::OnSurfaceFrame(const LdeWaylandServer::Frame& frame) {
  if (frame.size.IsEmpty()) {
    // A state-only commit carries new title/app id without new pixels. Update
    // an existing window; never create a window for a surface with no frame.
    if (!frame.title.empty() || !frame.app_id.empty()) {
      auto it = windows_.find(frame.surface_id);
      if (it != windows_.end()) {
        ApplyMetadata(it->second.get(), frame);
      }
    }
    return;
  }
  if (frame.size.width() > kMaxFrameDimension ||
      frame.size.height() > kMaxFrameDimension ||
      static_cast<uint64_t>(frame.size.width()) * frame.size.height() * 4 >
          kMaxFrameBytes) {
    LOG(ERROR) << "Client surface " << frame.surface_id << " sent a frame of "
               << frame.size.width() << "x" << frame.size.height()
               << " pixels, which is too large to show.";
    return;
  }

  const size_t row_bytes = static_cast<size_t>(frame.size.width()) * 4;
  const size_t expected = row_bytes * static_cast<size_t>(frame.size.height());
  if (frame.pixels.size() != expected) {
    LOG(ERROR) << "Client surface " << frame.surface_id << " sent "
               << frame.pixels.size() << " bytes for a " << frame.size.width()
               << "x" << frame.size.height() << " window; expected " << expected
               << ".";
    return;
  }

  SurfaceWindow* window = GetOrCreate(frame.surface_id, frame.size);
  if (!window) {
    LOG(WARNING) << "No shell container for client surface " << frame.surface_id
                 << "; its window is not shown.";
    return;
  }
  if (window->closed || !window->widget || !window->image) {
    return;
  }

  ApplyMetadata(window, frame);

  // The pixels arrive as BGRA32 in the byte order Wayland defines for
  // ARGB8888/XRGB8888, which is exactly Skia's N32 on a little-endian machine.
  SkBitmap bitmap;
  const SkImageInfo info = SkImageInfo::MakeN32(
      frame.size.width(), frame.size.height(),
      frame.opaque ? kOpaque_SkAlphaType : kPremul_SkAlphaType);
  if (!bitmap.tryAllocPixels(info)) {
    LOG(ERROR) << "Could not allocate a " << frame.size.width() << "x"
               << frame.size.height() << " bitmap for client surface "
               << frame.surface_id << ".";
    return;
  }
  if (bitmap.computeByteSize() != expected) {
    LOG(ERROR) << "The bitmap for client surface " << frame.surface_id
               << " has " << bitmap.computeByteSize() << " bytes; expected "
               << expected << ".";
    return;
  }
  memcpy(bitmap.getPixels(), frame.pixels.data(), expected);

  window->image->SetImage(
      ui::ImageModel::FromImageSkia(gfx::ImageSkia::CreateFrom1xBitmap(bitmap)));

  // The client owns the size of its window: it commits a buffer, and the window
  // takes that size. Widget bounds are in DIP. The server reports wl_output
  // scale 1, so one Wayland surface pixel is one DIP in its window.
  if (window->widget->GetWindowBoundsInScreen().size() != frame.size) {
    window->widget->SetSize(frame.size);
  }
}

void LdeWaylandWindows::OnSurfaceClosed(uint32_t surface_id) {
  auto it = windows_.find(surface_id);
  if (it == windows_.end()) {
    return;
  }
  CloseWindow(it->second.get());
  windows_.erase(it);
}

}  // namespace kibaos
