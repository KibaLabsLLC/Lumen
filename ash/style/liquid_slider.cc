// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/style/liquid_slider.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <string>
#include <vector>

#include "ash/style/kibaos_theme.h"
#include "base/i18n/rtl.h"
#include "base/strings/stringprintf.h"
#include "base/strings/utf_string_conversions.h"
#include "cc/paint/paint_flags.h"
#include "third_party/skia/include/core/SkPath.h"
#include "third_party/skia/include/core/SkPathBuilder.h"
#include "third_party/skia/include/core/SkRRect.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/chromeos/styles/cros_tokens_color_mappings.h"
#include "ui/color/color_provider.h"
#include "ui/compositor/compositor.h"
#include "ui/events/event.h"
#include "ui/events/gesture_event_details.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect_conversions.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/geometry/skia_conversions.h"
#include "ui/gfx/geometry/vector2d.h"
#include "ui/views/widget/widget.h"

namespace ash {

namespace {

// The label of the value bubble while the slider is pressed.
constexpr char kValueBubbleFormat[] = "%d%%";

// The filled tube is shorter than the Quick Settings tube so the handle has
// room to move inside the view.
constexpr double kTubeHeight = 14.0;

// Half of the handle at rest. The stretch from the physics is added to the
// length along the track, up to liquid::LiquidPhysics::kMaxHandleStretch.
constexpr double kHandleRadius = 11.0;

// The value bubble.
constexpr double kBubbleHeight = 22.0;
constexpr double kBubblePadding = 8.0;
constexpr double kBubbleGap = 6.0;
constexpr int kBubbleFontSize = 12;

// The focus ring.
constexpr float kFocusStrokeWidth = 2.f;
constexpr float kFocusOffset = 2.f;

// How far the surface line is sampled, in DIP. The physics surface is smooth,
// so every 3 DIP is plenty at any display scale.
constexpr double kSurfaceSampleStep = 3.0;

// Falls back to one animation frame when the compositor gives no previous
// timestamp.
constexpr base::TimeDelta kFallbackFrame = base::Milliseconds(16);

}  // namespace

LiquidSlider::LiquidSlider(views::SliderListener* listener, Style slider_style)
    : QuickSettingsSlider(listener, slider_style) {}

LiquidSlider::~LiquidSlider() {
  StopTicking();
}

void LiquidSlider::AddedToWidget() {
  // QuickSettingsSlider deliberately skips views::Slider::AddedToWidget() so a
  // slider that is attached does not announce its value twice. It only updates
  // the accessible value, which is a virtual call into the Quick Settings
  // version.
  views::Slider::UpdateAccessibleValue();
  SyncTrack();
  SyncTargetFromValue(/*snap=*/true);
  SchedulePaint();
}

void LiquidSlider::RemovedFromWidget() {
  StopTicking();
  dragging_ = false;
  last_pointer_time_ = base::TimeTicks();
  physics_.SetPressed(false);
}

void LiquidSlider::OnBoundsChanged(const gfx::Rect& previous_bounds) {
  QuickSettingsSlider::OnBoundsChanged(previous_bounds);
  SyncTrack();
  SyncTargetFromValue(/*snap=*/false);
  StartTicking();
}

bool LiquidSlider::IsVertical() const {
  const gfx::Rect content = GetContentsBounds();
  return content.height() > content.width();
}

double LiquidSlider::TrackPad() const {
  const gfx::Rect content = GetContentsBounds();
  const double length =
      IsVertical() ? content.height() : content.width();
  return std::min(static_cast<double>(GetValueIndicatorRadius()),
                  std::max(0.0, length / 2.0));
}

void LiquidSlider::SyncTrack() {
  const gfx::Rect content = GetContentsBounds();
  const double length = IsVertical() ? content.height() : content.width();
  physics_.SetTrack(length, TrackPad());
}

void LiquidSlider::SyncTargetFromValue(bool snap) {
  const double pad = TrackPad();
  const double usable =
      std::max(1.0, physics_.track_width() - 2.0 * pad);
  physics_.SetTargetFromPointer(pad + GetValue() * usable);
  if (snap) {
    physics_.SnapToTarget();
  }
}

void LiquidSlider::UpdateFromPointer(const gfx::Point& location,
                                     base::TimeTicks timestamp) {
  const gfx::Rect content = GetContentsBounds();
  const bool vertical = IsVertical();
  const double pad = TrackPad();
  const double length = vertical ? content.height() : content.width();
  const double usable = std::max(1.0, length - 2.0 * pad);

  double x = 0.0;
  if (vertical) {
    // Bottom to top: the value grows upward.
    x = content.bottom() - location.y();
  } else {
    x = location.x() - content.x();
    if (base::i18n::IsRTL()) {
      x = content.width() - x;
    }
  }
  const double position = std::clamp(x, pad, pad + usable);

  double dt = 0.0;
  if (!last_pointer_time_.is_null() && timestamp > last_pointer_time_) {
    dt = (timestamp - last_pointer_time_).InSecondsF();
  }
  last_pointer_time_ = timestamp;
  physics_.SetTargetFromPointer(position, dt);
  SetValueForUser(static_cast<float>((position - pad) / usable));
}

void LiquidSlider::SetDragging(bool dragging) {
  dragging_ = dragging;
  physics_.SetPressed(dragging);
  StartTicking();
}

void LiquidSlider::EndDrag() {
  if (!dragging_) {
    return;
  }
  last_pointer_time_ = base::TimeTicks();
  SetDragging(false);
  OnSliderDragEnded();
}

bool LiquidSlider::OnMousePressed(const ui::MouseEvent& event) {
  if (!event.IsOnlyLeftMouseButton()) {
    return false;
  }
  if (!dragging_) {
    SetDragging(true);
    OnSliderDragStarted();
  }
  last_pointer_time_ = base::TimeTicks();
  UpdateFromPointer(event.location(), event.time_stamp());
  return true;
}

bool LiquidSlider::OnMouseDragged(const ui::MouseEvent& event) {
  // A drag without a press (for example after a lost capture) restarts the
  // drag state instead of moving the handle with no way to end it.
  if (!dragging_) {
    SetDragging(true);
    OnSliderDragStarted();
  }
  UpdateFromPointer(event.location(), event.time_stamp());
  return true;
}

void LiquidSlider::OnMouseReleased(const ui::MouseEvent& /*event*/) {
  EndDrag();
}

void LiquidSlider::OnMouseCaptureLost() {
  // The release goes to whoever took capture, so end the drag here. Without
  // this the press bubble would stay up and the listener would never see the
  // drag end.
  EndDrag();
  QuickSettingsSlider::OnMouseCaptureLost();
}

void LiquidSlider::OnGestureEvent(ui::GestureEvent* event) {
  switch (event->type()) {
    case ui::EventType::kGestureTapDown:
      if (!dragging_) {
        SetDragging(true);
        OnSliderDragStarted();
      }
      last_pointer_time_ = base::TimeTicks();
      [[fallthrough]];
    case ui::EventType::kGestureScrollBegin:
    case ui::EventType::kGestureScrollUpdate:
      UpdateFromPointer(event->location(), event->time_stamp());
      event->SetHandled();
      break;
    case ui::EventType::kGestureTapCancel:
      // A cancelled tap sends no GestureEnd, so release the press here.
      EndDrag();
      event->SetHandled();
      break;
    case ui::EventType::kGestureEnd:
      UpdateFromPointer(event->location(), event->time_stamp());
      event->SetHandled();
      if (event->details().touch_points() <= 1) {
        EndDrag();
      }
      break;
    default:
      break;
  }
}

void LiquidSlider::AnimationProgressed(const gfx::Animation* animation) {
  views::Slider::AnimationProgressed(animation);
  // The spring is the animation of the handle; the value only moves the
  // target, so keyboard and accessibility changes slosh like a drag does.
  SyncTargetFromValue(/*snap=*/false);
  StartTicking();
}

void LiquidSlider::AnimationEnded(const gfx::Animation* animation) {
  views::Slider::AnimationEnded(animation);
  SyncTargetFromValue(/*snap=*/false);
  StartTicking();
}

void LiquidSlider::StartTicking() {
  if (gfx::Animation::PrefersReducedMotion()) {
    physics_.SnapToTarget();
    SchedulePaint();
    return;
  }
  if (observing_compositor_) {
    return;
  }
  if (!GetWidget()) {
    return;
  }
  ui::Compositor* compositor = GetWidget()->GetCompositor();
  if (!compositor) {
    return;
  }
  compositor_ = compositor;
  compositor_->AddAnimationObserver(this);
  observing_compositor_ = true;
  last_frame_ = base::TimeTicks();
}

void LiquidSlider::StopTicking() {
  if (!observing_compositor_) {
    return;
  }
  observing_compositor_ = false;
  last_frame_ = base::TimeTicks();
  if (compositor_) {
    compositor_->RemoveAnimationObserver(this);
    compositor_ = nullptr;
  }
}

void LiquidSlider::OnAnimationStep(base::TimeTicks timestamp) {
  const base::TimeDelta delta =
      last_frame_.is_null() ? kFallbackFrame : timestamp - last_frame_;
  last_frame_ = timestamp;

  physics_.Step(delta.InSecondsF());
  SchedulePaint();

  if (physics_.IsCalm()) {
    StopTicking();
  }
}

void LiquidSlider::OnCompositingShuttingDown(ui::Compositor* compositor) {
  // The compositor removes its observers itself; do not call back into it.
  observing_compositor_ = false;
  compositor_ = nullptr;
  last_frame_ = base::TimeTicks();
}

void LiquidSlider::OnPaint(gfx::Canvas* canvas) {
  const gfx::Rect content = GetContentsBounds();
  if (content.IsEmpty()) {
    return;
  }

  // The track is a rounded tube. It runs left to right in a wide view and
  // bottom to top in a tall one; the same code paints both, and every size is
  // clamped so a tiny or huge slider still stays inside its own bounds. Sizes
  // are DIP, so the canvas draws them at the right size at every display scale.
  const bool vertical = IsVertical();
  const double length = vertical ? content.height() : content.width();
  const double cross = vertical ? content.width() : content.height();
  const double pad = TrackPad();
  const double tube = std::max(1.0, std::min(kTubeHeight, cross));
  const double tube_radius = tube / 2.0;
  const double center_x = content.CenterPoint().x();
  const double center_y = content.CenterPoint().y();
  const double track_start_x = static_cast<double>(content.x());
  const double track_start_y = static_cast<double>(content.bottom());

  // Maps a point on the track: |s| DIP from the start (left or bottom),
  // |across| DIP from the centre line (positive is down or right).
  auto map = [&](double s, double across) -> gfx::PointF {
    return vertical ? gfx::PointF(center_x + across, track_start_y - s)
                    : gfx::PointF(track_start_x + s, center_y + across);
  };

  const gfx::RectF tube_rect =
      vertical
          ? gfx::RectF(center_x - tube_radius,
                       static_cast<double>(content.y()), tube, length)
          : gfx::RectF(track_start_x, center_y - tube_radius, length, tube);

  const double handle_s =
      std::clamp(physics_.handle_position(), 0.0, length);

  cc::PaintFlags flags;
  flags.setAntiAlias(true);

  // The empty tube uses the mockup's soft track colour.
  flags.setColor(kibaos::kMockupTile);
  canvas->DrawRoundRect(tube_rect, tube_radius, flags);

  // The clip is the track's exact shape: the rounded pill. Everything liquid is
  // drawn inside it and nothing can leave the slider, at any value, wave
  // height or flick speed.
  SkPathBuilder clip_builder;
  clip_builder.addRRect(SkRRect::MakeRectXY(gfx::RectFToSkRect(tube_rect),
                                            tube_radius, tube_radius));
  const SkPath water_clip = clip_builder.detach();

  // The resting surface sits a little below the top of the tube, leaving room
  // for the meniscus and the waves. Waves are clamped between the top of the
  // tube and a trough near the bottom, so the liquid never leaves the track.
  const double rest_inset = std::clamp(tube * 0.18, 1.5, 3.0);
  const double headroom = std::max(0.0, rest_inset);
  const double trough = std::max(0.0, tube - rest_inset - 1.0);
  const double rest_across = rest_inset - tube_radius;

  // The liquid fills the track from its start to the handle. The handle covers
  // the end, so there is no gap to bridge.
  const double water_len = std::clamp(handle_s, 0.0, length);

  canvas->Save();
  canvas->ClipPath(water_clip, /*do_anti_alias=*/true);

  if (water_len > 0.5) {
    // The surface runs along the track: over s in [0, water_len] for a
    // horizontal slider (the wave lifts the top edge), or across the tube
    // width at s = water_len for a vertical slider (the wave lifts the top of
    // the liquid column). |u| is the coordinate along the surface: DIP from
    // the start wall for horizontal, DIP from the tube centre for vertical.
    auto surface_lift = [&](double u) -> double {
      const double coord = vertical ? u + tube_radius : u;
      return std::clamp(physics_.surface_at(coord), -trough, headroom);
    };
    auto surface_point = [&](double u) -> gfx::PointF {
      const double lift = surface_lift(u);
      return vertical ? map(water_len + lift, u) : map(u, rest_across - lift);
    };
    const double u_start = vertical ? -tube_radius : 0.0;
    const double u_end = vertical ? tube_radius : water_len;

    // Sample the surface and join the samples with quadratic curves through
    // their midpoints, so the wave is a smooth liquid curve.
    std::vector<gfx::PointF> surface;
    surface.reserve(static_cast<size_t>((u_end - u_start) / kSurfaceSampleStep) +
                    2);
    for (double u = u_start; u < u_end; u += kSurfaceSampleStep) {
      surface.push_back(surface_point(u));
    }
    surface.push_back(surface_point(u_end));

    SkPathBuilder liquid;
    const gfx::PointF bottom_start =
        vertical ? map(0.0, -tube_radius) : map(0.0, tube_radius);
    liquid.moveTo(bottom_start.x(), bottom_start.y());
    liquid.lineTo(surface.front().x(), surface.front().y());
    for (size_t i = 1; i + 1 < surface.size(); ++i) {
      const gfx::PointF mid((surface[i].x() + surface[i + 1].x()) / 2.0f,
                            (surface[i].y() + surface[i + 1].y()) / 2.0f);
      liquid.quadTo(surface[i].x(), surface[i].y(), mid.x(), mid.y());
    }
    liquid.lineTo(surface.back().x(), surface.back().y());
    const gfx::PointF bottom_end =
        vertical ? map(0.0, tube_radius) : map(water_len, tube_radius);
    liquid.lineTo(bottom_end.x(), bottom_end.y());
    liquid.close();
    flags.setColor(kibaos::kMockupAccent);
    canvas->DrawPath(liquid.detach(), flags);

    // A soft highlight just below the surface reads as the wet top of the
    // liquid and makes the wave readable without any blur.
    if (surface.size() >= 3) {
      constexpr double kGlintOffset = 2.5;
      std::vector<gfx::PointF> line;
      line.reserve(surface.size());
      auto glint_point = [&](double u) -> gfx::PointF {
        const double lift = surface_lift(u) - kGlintOffset;
        return vertical ? map(water_len + lift, u)
                        : map(u, rest_across - lift);
      };
      for (double u = u_start; u < u_end; u += kSurfaceSampleStep) {
        line.push_back(glint_point(u));
      }
      line.push_back(glint_point(u_end));
      if (line.size() >= 2) {
        SkPathBuilder glint;
        glint.moveTo(line.front().x(), line.front().y());
        for (size_t i = 1; i + 1 < line.size(); ++i) {
          const gfx::PointF mid((line[i].x() + line[i + 1].x()) / 2.0f,
                                (line[i].y() + line[i + 1].y()) / 2.0f);
          glint.quadTo(line[i].x(), line[i].y(), mid.x(), mid.y());
        }
        glint.lineTo(line.back().x(), line.back().y());
        cc::PaintFlags glint_flags;
        glint_flags.setAntiAlias(true);
        glint_flags.setStyle(cc::PaintFlags::kStroke_Style);
        glint_flags.setStrokeWidth(2.0f);
        glint_flags.setStrokeCap(cc::PaintFlags::Cap::kRound_Cap);
        glint_flags.setColor(SkColorSetARGB(0x66, 0xFF, 0xFF, 0xFF));
        canvas->DrawPath(glint.detach(), glint_flags);
      }
    }
  }

  // Droplets thrown up by a hard flick. Clipped to the track like the water, so
  // a drop can never land outside the slider.
  if (tube_radius >= 1.0 && water_len >= 1.0) {
    const double drop_limit =
        std::min({liquid::LiquidPhysics::kDropletRadius,
                  std::max(0.35, headroom), std::max(0.35, water_len / 2.0)});
    const double drop_radius =
        std::max(0.35, std::min(drop_limit, tube_radius - 0.5));
    const double across_lo = -tube_radius + drop_radius;
    const double across_hi = tube_radius - drop_radius;
    for (const liquid::Droplet& droplet : physics_.droplets()) {
      if (!droplet.active) {
        continue;
      }
      const double s = std::clamp(
          droplet.x, drop_radius,
          std::max(drop_radius, water_len - drop_radius));
      gfx::PointF drop_center;
      if (vertical) {
        // For a vertical slider the surface is the horizontal line at the top
        // of the liquid: a drop rises above it along the track and spreads
        // across the tube in proportion to where it left the surface.
        const double across = std::clamp(
            (s / water_len) * 2.0 * tube_radius - tube_radius,
            std::min(across_lo, across_hi), std::max(across_lo, across_hi));
        const double rise = std::clamp(
            water_len + droplet.y, drop_radius, std::max(drop_radius, length));
        drop_center = map(rise, across);
      } else {
        const double across = std::clamp(
            rest_across - droplet.y, std::min(across_lo, across_hi),
            std::max(across_lo, across_hi));
        drop_center = map(s, across);
      }
      flags.setColor(kibaos::kMockupAccent);
      canvas->DrawCircle(drop_center, static_cast<float>(drop_radius), flags);
      flags.setColor(SkColorSetARGB(0x80, 0xFF, 0xFF, 0xFF));
      canvas->DrawCircle(
          gfx::PointF(drop_center.x() - 1.2f, drop_center.y() - 1.2f),
          static_cast<float>(drop_radius) * 0.35f, flags);
    }
  }

  canvas->Restore();

  // The handle: a white thumb over the blue water. It stretches along the track
  // with speed and squashes across it to keep its volume. It is clamped so it
  // always fits inside the slider's content box, even at 0% or 100%.
  const double handle_radius =
      std::max(3.0, std::min({kHandleRadius, cross / 2.0 - 1.0, length / 2.0}));
  // The thumb may stretch along the track, but never past the content box at
  // either end, so at 0 % or 100 % it stays fully inside the slider.
  const double stretch_room =
      std::max(0.0, std::min(handle_s, length - handle_s) - handle_radius);
  const float stretch = static_cast<float>(
      std::clamp(physics_.handle_stretch(), 0.0, stretch_room));
  const double handle_along = handle_radius + stretch;
  const double handle_across =
      std::max(handle_radius * 0.72,
               handle_radius - physics_.handle_stretch() * 0.22);
  const gfx::PointF handle_point = map(handle_s, 0.0);
  const gfx::RectF handle_rect =
      vertical
          ? gfx::RectF(handle_point.x() - handle_across,
                       handle_point.y() - handle_along, 2.0 * handle_across,
                       2.0 * handle_along)
          : gfx::RectF(handle_point.x() - handle_along,
                       handle_point.y() - handle_across, 2.0 * handle_along,
                       2.0 * handle_across);
  const float handle_corner = static_cast<float>(handle_across);
  flags.setColor(SkColorSetARGB(0x26, 0x1F, 0x1F, 0x1F));
  canvas->DrawRoundRect(
      gfx::RectF(handle_rect.x(), handle_rect.y() + 1.5, handle_rect.width(),
                 handle_rect.height()),
      handle_corner, flags);
  flags.setColor(SK_ColorWHITE);
  canvas->DrawRoundRect(handle_rect, handle_corner, flags);

  // The value bubble, scaled by the press spring. It stays inside the view.
  const double press = physics_.press_amount();
  if (press > 0.01) {
    const std::u16string text = base::UTF8ToUTF16(
        base::StringPrintf(kValueBubbleFormat,
                           static_cast<int>(GetValue() * 100.0f + 0.5f)));
    const gfx::FontList font({"Google Sans", "Roboto"}, gfx::Font::NORMAL,
                             kBubbleFontSize, gfx::Font::Weight::MEDIUM);
    const double bubble_width =
        gfx::Canvas::GetStringWidth(text, font) + 2.0 * kBubblePadding;

    gfx::RectF bubble;
    if (vertical) {
      const double bubble_left =
          std::clamp(handle_point.x() - bubble_width / 2.0,
                     static_cast<double>(content.x()),
                     std::max(static_cast<double>(content.x()),
                              content.right() - bubble_width));
      const double bubble_top =
          std::clamp(handle_point.y() - handle_radius - kBubbleGap - kBubbleHeight,
                     static_cast<double>(content.y()),
                     std::max(static_cast<double>(content.y()),
                              content.bottom() - kBubbleHeight));
      bubble = gfx::RectF(bubble_left, bubble_top, bubble_width, kBubbleHeight);
    } else {
      const double bubble_left =
          std::clamp(handle_point.x() + handle_radius + kBubbleGap,
                     static_cast<double>(content.x()),
                     std::max(static_cast<double>(content.x()),
                              content.right() - bubble_width));
      bubble = gfx::RectF(bubble_left, center_y - kBubbleHeight / 2.0,
                          bubble_width, kBubbleHeight);
    }

    const double scale = 0.6 + 0.4 * press;
    canvas->Save();
    const gfx::PointF bubble_center = bubble.CenterPoint();
    canvas->Translate(gfx::Vector2d(
        static_cast<int>((1.0 - scale) * bubble_center.x()),
        static_cast<int>((1.0 - scale) * bubble_center.y())));
    canvas->Scale(static_cast<float>(scale), static_cast<float>(scale));

    flags.setColor(kibaos::kMockupAccent);
    canvas->DrawRoundRect(bubble, kBubbleHeight / 2.0, flags);
    canvas->DrawStringRectWithFlags(
        text, font, SK_ColorWHITE, gfx::ToEnclosingRect(bubble),
        gfx::Canvas::TEXT_ALIGN_CENTER | gfx::Canvas::NO_SUBPIXEL_RENDERING);
    canvas->Restore();
  }

  // The focus ring, as in QuickSettingsSlider, painted last.
  if (HasFocus()) {
    cc::PaintFlags ring;
    ring.setAntiAlias(true);
    ring.setStyle(cc::PaintFlags::kStroke_Style);
    ring.setStrokeWidth(kFocusStrokeWidth);
    ring.setColor(kibaos::kMockupAccent);
    canvas->DrawRoundRect(
        gfx::RectF(tube_rect.x() - kFocusOffset, tube_rect.y() - kFocusOffset,
                   tube_rect.width() + 2.0 * kFocusOffset,
                   tube_rect.height() + 2.0 * kFocusOffset),
        tube_radius + kFocusOffset, ring);
  }
}

BEGIN_METADATA(LiquidSlider)
END_METADATA

}  // namespace ash
