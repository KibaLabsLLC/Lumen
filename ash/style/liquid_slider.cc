// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/style/liquid_slider.h"

#include <algorithm>
#include <cmath>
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

// The filled tube is shorter than the Quick Settings tube so a slosh has room
// to rise inside the view without being clipped.
constexpr double kTubeHeight = 14.0;

// Half of the handle at rest. The stretch from the physics is added to the
// width, up to liquid::LiquidPhysics::kMaxHandleStretch.
constexpr double kHandleRadius = 11.0;

// Longest waist of the tapered meniscus that joins the liquid to the handle.
constexpr double kNeckLength = 12.0;

// The value bubble.
constexpr double kBubbleHeight = 22.0;
constexpr double kBubblePadding = 8.0;
constexpr double kBubbleGap = 6.0;
constexpr int kBubbleFontSize = 12;

// The focus ring.
constexpr float kFocusStrokeWidth = 2.f;
constexpr float kFocusOffset = 2.f;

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
  physics_.SetPressed(false);
}

void LiquidSlider::OnBoundsChanged(const gfx::Rect& previous_bounds) {
  QuickSettingsSlider::OnBoundsChanged(previous_bounds);
  SyncTrack();
  SyncTargetFromValue(/*snap=*/false);
  StartTicking();
}

double LiquidSlider::TrackPad() const {
  const gfx::Rect content = GetContentsBounds();
  return std::min(static_cast<double>(GetValueIndicatorRadius()),
                  content.width() / 2.0);
}

void LiquidSlider::SyncTrack() {
  physics_.SetTrack(GetContentsBounds().width(), TrackPad());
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

void LiquidSlider::UpdateFromPointer(const gfx::Point& location) {
  const gfx::Rect content = GetContentsBounds();
  const double pad = TrackPad();
  const double usable = std::max(1.0, content.width() - 2.0 * pad);

  double x = location.x() - content.x();
  if (base::i18n::IsRTL()) {
    x = content.width() - x;
  }
  const double position = std::clamp(x, pad, pad + usable);

  physics_.SetTargetFromPointer(position);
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
  UpdateFromPointer(event.location());
  return true;
}

bool LiquidSlider::OnMouseDragged(const ui::MouseEvent& event) {
  // A drag without a press (for example after a lost capture) restarts the
  // drag state instead of moving the handle with no way to end it.
  if (!dragging_) {
    SetDragging(true);
    OnSliderDragStarted();
  }
  UpdateFromPointer(event.location());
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
      [[fallthrough]];
    case ui::EventType::kGestureScrollBegin:
    case ui::EventType::kGestureScrollUpdate:
      UpdateFromPointer(event->location());
      event->SetHandled();
      break;
    case ui::EventType::kGestureTapCancel:
      // A cancelled tap sends no GestureEnd, so release the press here.
      EndDrag();
      event->SetHandled();
      break;
    case ui::EventType::kGestureEnd:
      UpdateFromPointer(event->location());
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

  const double pad = TrackPad();
  const double center_y = content.CenterPoint().y();
  const double tube_top = center_y - kTubeHeight / 2.0;
  const double tube_bottom = center_y + kTubeHeight / 2.0;
  const double handle_x = content.x() + physics_.handle_position();
  const double liquid_length = physics_.liquid_length();
  // The water stops at the handle's near edge; the neck closes the gap.
  const double drawn_length =
      std::max(0.0, std::min(liquid_length,
                            handle_x - content.x() - kHandleRadius));
  const double liquid_end = content.x() + drawn_length;

  cc::PaintFlags flags;
  flags.setAntiAlias(true);

  // The empty tube uses the mockup's dark blue track.
  flags.setColor(kibaos::kMockupTile);
  canvas->DrawRoundRect(
      gfx::RectF(content.x(), tube_top, content.width(), kTubeHeight),
      kTubeHeight / 2.0, flags);

  // The tube fills the middle of the content box, so the strip above it is the
  // only room a crest has. The physics soft-clamps the surface at 9 DIP, which
  // is more than this room at the Quick Settings height: 22 DIP of tube in 32
  // DIP leaves 5 DIP above the tube. The drawn wave is clamped to the room, so
  // the water stays inside the view at any speed. A very hard slosh goes flat
  // at the top of the content box instead of leaving a cut edge.
  const double headroom = std::max(0.0, tube_top - content.y());
  // Returns by value: clamp() returns a reference, and its input here is a
  // temporary.
  const auto lift_at = [&](double x) -> double {
    return std::clamp(physics_.surface_at(x), -kTubeHeight, headroom);
  };

  // The water is clipped to the tube, and to the strip above the tube's flat
  // top so a crest can swell over the rim. The strip stops short of the round
  // caps, where a square corner would read as a box, not as liquid.
  const float cap = static_cast<float>(kTubeHeight / 2.0);
  // `SkPath` in this tree has no drawing calls, so the clip is built with
  // `SkPathBuilder` and moved into a path at the end.
  SkPathBuilder water_clip_builder;
  water_clip_builder.addRRect(SkRRect::MakeRectXY(
      gfx::RectFToSkRect(
          gfx::RectF(content.x(), tube_top, content.width(), kTubeHeight)),
      kTubeHeight / 2.0, kTubeHeight / 2.0));
  if (headroom > 0.0 && content.width() > kTubeHeight) {
    water_clip_builder.addRect(SkRect::MakeLTRB(
        static_cast<float>(content.x()) + cap,
        static_cast<float>(tube_top - headroom),
        static_cast<float>(content.right()) - cap,
        static_cast<float>(tube_top) + 1.f));
  }
  const SkPath water_clip = water_clip_builder.detach();

  canvas->Save();
  canvas->ClipPath(water_clip, /*do_anti_alias=*/true);

  flags.setColor(kibaos::kMockupAccent);
  if (drawn_length > 0.0) {
    // Sample the surface and join the samples with quadratic curves through
    // their midpoints, so the wave is a smooth liquid curve instead of a
    // polyline with visible corners.
    std::vector<gfx::PointF> surface;
    surface.reserve(static_cast<size_t>(drawn_length / 3.0) + 2);
    for (double x = 0.0; x < drawn_length; x += 3.0) {
      surface.emplace_back(content.x() + x, tube_top - lift_at(x));
    }
    surface.emplace_back(liquid_end, tube_top - lift_at(drawn_length));

    SkPathBuilder liquid;
    liquid.moveTo(content.x(), tube_bottom);
    liquid.lineTo(surface.front().x(), surface.front().y());
    for (size_t i = 1; i + 1 < surface.size(); ++i) {
      const gfx::PointF mid((surface[i].x() + surface[i + 1].x()) / 2.0f,
                            (surface[i].y() + surface[i + 1].y()) / 2.0f);
      liquid.quadTo(surface[i].x(), surface[i].y(), mid.x(), mid.y());
    }
    liquid.lineTo(surface.back().x(), surface.back().y());
    liquid.lineTo(liquid_end, tube_bottom);
    liquid.close();
    canvas->DrawPath(liquid.detach(), flags);

    // A soft highlight follows just below the surface. It reads as the wet top
    // of the liquid and keeps the wave readable without any blur.
    if (surface.size() >= 3) {
      SkPathBuilder glint;
      glint.moveTo(surface.front().x() + 2.0f, surface.front().y() + 2.5f);
      for (size_t i = 1; i + 1 < surface.size(); ++i) {
        const gfx::PointF mid((surface[i].x() + surface[i + 1].x()) / 2.0f,
                              (surface[i].y() + surface[i + 1].y()) / 2.0f);
        glint.quadTo(surface[i].x(), surface[i].y() + 2.5f, mid.x(),
                     mid.y() + 2.5f);
      }
      glint.lineTo(surface.back().x() - 2.0f, surface.back().y() + 2.5f);
      cc::PaintFlags glint_flags;
      glint_flags.setAntiAlias(true);
      glint_flags.setStyle(cc::PaintFlags::kStroke_Style);
      glint_flags.setStrokeWidth(2.0f);
      glint_flags.setStrokeCap(cc::PaintFlags::Cap::kRound_Cap);
      glint_flags.setColor(SkColorSetARGB(0x66, 0xFF, 0xFF, 0xFF));
      canvas->DrawPath(glint.detach(), glint_flags);
    }
  }
  canvas->Restore();

  // The meniscus bridge: a smooth tapered neck that joins the water surface to
  // the handle. The waist pinches when the liquid trails the handle and widens
  // as the two meet, like surface tension drawing a drop back into a body.
  if (drawn_length > 0.0) {
    flags.setColor(kibaos::kMockupAccent);
    const double start_x = std::max(content.x() + 1.0, liquid_end - 4.0);
    const double start_y = tube_top - lift_at(drawn_length);
    const double gap = std::max(0.0, handle_x - liquid_end);
    const double waist = std::clamp(gap * 0.24, 3.0, kNeckLength);
    const double neck_half = kTubeHeight * 0.36 + std::min(3.0, gap * 0.05);
    SkPathBuilder neck;
    neck.moveTo(start_x, start_y);
    neck.cubicTo(start_x + waist, center_y - neck_half,
                 handle_x - waist, center_y - neck_half,
                 handle_x, center_y - kHandleRadius * 0.9);
    neck.lineTo(handle_x, center_y + kHandleRadius * 0.9);
    neck.cubicTo(handle_x - waist, center_y + neck_half,
                 start_x + waist, center_y + neck_half,
                 start_x, tube_bottom);
    neck.close();
    canvas->DrawPath(neck.detach(), flags);
  }

  // The droplets thrown by the splash. The physics bounces them off a ceiling
  // above the centre line, which is taller than the room above the tube in this
  // view, so the painter also holds every drop inside the content box.
  constexpr double kDropletRadius = liquid::LiquidPhysics::kDropletRadius;
  const double drop_x_offset = content.x() + pad;
  const double drop_top = content.y() + kDropletRadius;
  const double drop_bottom =
      std::max(drop_top, content.bottom() - kDropletRadius);
  for (const liquid::Droplet& droplet : physics_.droplets()) {
    if (!droplet.active) {
      continue;
    }
    const gfx::PointF drop_center(
        drop_x_offset + droplet.x,
        std::clamp(center_y - droplet.y, drop_top, drop_bottom));
    flags.setColor(kibaos::kMockupAccent);
    canvas->DrawCircle(drop_center, static_cast<float>(kDropletRadius), flags);
    flags.setColor(SkColorSetARGB(0x80, 0xFF, 0xFF, 0xFF));
    canvas->DrawCircle(
        gfx::PointF(drop_center.x() - 1.2f, drop_center.y() - 1.2f),
        static_cast<float>(kDropletRadius) * 0.35f, flags);
  }

  // The handle: a white thumb over the blue water. It stretches along the track
  // with speed and squashes across it to keep its volume, then joins the water
  // through the meniscus above.
  const float stretch = static_cast<float>(physics_.handle_stretch());
  const float handle_ry = static_cast<float>(
      std::max(8.5, kHandleRadius - physics_.handle_stretch() * 0.22));
  const float handle_rx = static_cast<float>(kHandleRadius) + stretch;
  flags.setColor(SkColorSetARGB(0x26, 0x1F, 0x1F, 0x1F));
  canvas->DrawRoundRect(
      gfx::RectF(handle_x - handle_rx, center_y - handle_ry + 1.5,
                 2.0 * handle_rx, 2.0 * handle_ry),
      handle_ry, flags);
  flags.setColor(SK_ColorWHITE);
  canvas->DrawRoundRect(
      gfx::RectF(handle_x - handle_rx, center_y - handle_ry,
                 2.0 * handle_rx, 2.0 * handle_ry),
      handle_ry, flags);

  // The value bubble, scaled by the press spring.
  const double press = physics_.press_amount();
  if (press > 0.01) {
    const std::u16string text = base::UTF8ToUTF16(
        base::StringPrintf(kValueBubbleFormat,
                           static_cast<int>(GetValue() * 100.0f + 0.5f)));
    const gfx::FontList font({"Google Sans", "Roboto"}, gfx::Font::NORMAL,
                             kBubbleFontSize, gfx::Font::Weight::MEDIUM);
    const double bubble_width =
        gfx::Canvas::GetStringWidth(text, font) + 2.0 * kBubblePadding;
    const double bubble_left =
        std::clamp(handle_x + kHandleRadius + kBubbleGap,
                   static_cast<double>(content.x()),
                   std::max(static_cast<double>(content.x()),
                            content.right() - bubble_width));
    const gfx::RectF bubble(bubble_left, center_y - kBubbleHeight / 2.0,
                            bubble_width, kBubbleHeight);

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
        text, font, SK_ColorWHITE,
        gfx::ToEnclosingRect(bubble),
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
        gfx::RectF(content.x() - kFocusOffset, tube_top - kFocusOffset,
                   content.width() + 2.0 * kFocusOffset,
                   kTubeHeight + 2.0 * kFocusOffset),
        kTubeHeight / 2.0 + kFocusOffset, ring);
  }
}

BEGIN_METADATA(LiquidSlider)
END_METADATA

}  // namespace ash
