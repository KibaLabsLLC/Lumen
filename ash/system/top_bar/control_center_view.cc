// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/system/top_bar/control_center_view.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

#include "ash/public/cpp/bluetooth_config_service.h"
#include "ash/session/session_controller_impl.h"
#include "ash/shell.h"
#include "ash/style/dark_light_mode_controller_impl.h"
#include "ash/style/kibaos_theme.h"
#include "ash/system/bluetooth/bluetooth_state_cache.h"
#include "ash/system/brightness_control_delegate.h"
#include "ash/system/kibaos/kiba_app_launcher.h"
#include "ash/system/kibaos/kiba_icon_theme.h"
#include "base/functional/bind.h"
#include "base/i18n/time_formatting.h"
#include "base/location.h"
#include "base/strings/string_number_conversions.h"
#include "base/time/time.h"
#include "cc/paint/paint_flags.h"
#include "chromeos/ash/components/audio/cras_audio_handler.h"
#include "chromeos/ash/components/network/network_handler.h"
#include "chromeos/ash/components/network/network_handler_callbacks.h"
#include "chromeos/ash/components/network/network_state.h"
#include "chromeos/ash/components/network/network_state_handler.h"
#include "chromeos/ash/components/network/network_type_pattern.h"
#include "chromeos/ash/components/network/technology_state_controller.h"
#include "chromeos/ash/services/bluetooth_config/public/cpp/cros_bluetooth_config_util.h"
#include "third_party/skia/include/core/SkColor.h"
#include "third_party/skia/include/core/SkPath.h"
#include "third_party/skia/include/core/SkPathBuilder.h"
#include "third_party/skia/include/core/SkRect.h"
#include "ui/events/event.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/font_list.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/message_center/message_center.h"

namespace ash {

namespace {

constexpr int kPanelWidth = 444;
constexpr int kPanelHeight = 348;
constexpr float kPanelRadius = 28.0f;

constexpr int kTileSize = 72;
constexpr int kTileRadius = 22;
constexpr int kTileLeft = 24;
constexpr int kTileTop = 17;
constexpr int kTileGap = 9;
constexpr int kTileLabelTop = 94;
constexpr int kTileLabelHeight = 18;

constexpr int kSliderIconX = 34;
constexpr int kSliderLeft = 62;
constexpr int kSliderRight = 422;
constexpr int kSliderWidth = kSliderRight - kSliderLeft;
constexpr float kTrackHeight = 12.0f;
constexpr int kBrightnessRowY = 132;
constexpr int kVolumeRowY = 180;
constexpr float kThumbRadius = 11.0f;

constexpr int kMediaCardLeft = 20;
constexpr int kMediaCardTop = 200;
constexpr int kMediaCardWidth = 404;
constexpr int kMediaCardHeight = 82;
constexpr float kMediaCardRadius = 18.0f;
constexpr int kMediaTop = 210;
constexpr int kMediaArtSize = 62;
constexpr int kMediaArtLeft = 28;
constexpr int kMediaCenterY = 241;
constexpr int kPrevButtonX = 300;
constexpr int kPlayButtonX = 346;
constexpr int kNextButtonX = 392;

constexpr int kFooterLineY = 292;
constexpr int kFooterCenterY = 320;

// Smallest slider change that repaints. Platform values can differ in the last
// bit from the local drag value; that must not schedule extra paints.
constexpr double kSliderEpsilon = 1e-4;

// Material 3 light-theme slider track and divider hairlines.
constexpr SkColor kTrackColor = SkColorSetRGB(0xE1, 0xE5, 0xEA);
constexpr SkColor kFooterLine = SkColorSetRGB(0xE1, 0xE5, 0xEA);
// Soft container of the media card and the album artwork fills.
constexpr SkColor kMediaCardFill = SkColorSetRGB(0xF2, 0xF5, 0xFB);
constexpr SkColor kAlbumFill = SkColorSetRGB(0x6D, 0x5A, 0xD6);
constexpr SkColor kAlbumHill = SkColorSetRGB(0xB9, 0xA8, 0xF5);
constexpr SkColor kAlbumHillLow = SkColorSetRGB(0x9F, 0x8B, 0xEC);

// The panel palette for light and dark mode. The dark values match the dark
// surfaces of ash::kibaos (ash/style/kibaos_theme.cc): an opaque dark panel,
// soft charcoal tiles and cards, light text and a brighter blue accent.
struct PanelPalette {
  SkColor panel;
  SkColor outline;
  SkColor tile;
  SkColor text;
  SkColor muted;
  SkColor track;
  SkColor line;
  SkColor card;
  SkColor accent;
  SkColor active_fill;
  // Pack icons are dark glyphs, so they only draw on the light surfaces. In
  // dark mode the painted light glyphs are used instead.
  bool use_pack_icons;
};

PanelPalette MakePanelPalette(bool dark) {
  if (!dark) {
    return PanelPalette{
        kibaos::kMockupPanel,
        kibaos::kMockupGlassBorder,
        kibaos::kMockupTile,
        kibaos::kMockupText,
        kibaos::kMockupTextMuted,
        kTrackColor,
        kFooterLine,
        kMediaCardFill,
        kibaos::kMockupAccent,
        kibaos::kMockupActive,
        /*use_pack_icons=*/true,
    };
  }
  return PanelPalette{
      kibaos::kMockupPanelDark,
      kibaos::kMockupGlassBorderDark,
      kibaos::kMockupTileDark,
      kibaos::kMockupTextDark,
      kibaos::kMockupTextMutedDark,
      kibaos::kMockupTrackDark,
      kibaos::kMockupTrackDark,
      kibaos::kMockupTileDark,
      kibaos::kMockupAccentDark,
      kibaos::kMockupActiveDark,
      /*use_pack_icons=*/false,
  };
}

// Bundled pack icons are 64 px; an installed theme can offer up to 512 px.
// Anything larger is rejected so OnPaint never scales a huge image.
constexpr int kMaxPanelIconPixels = 512;

// Returns true when |icon| is safe to draw scaled to |size| pixels.
bool IsUsablePanelIcon(const gfx::ImageSkia& icon, int size) {
  return !icon.isNull() && icon.width() > 0 && icon.height() > 0 &&
         icon.width() <= kMaxPanelIconPixels &&
         icon.height() <= kMaxPanelIconPixels && size > 0;
}

// Resolves one panel icon from the installed icon packs (Colloid by default).
// Returns a null image when the pack has no usable icon for |name|. Runs in
// the constructor, not in OnPaint.
gfx::ImageSkia LoadPanelIcon(std::string_view name) {
  gfx::ImageSkia icon = kibaos::GetKibaThemedIcon(name);
  if (!IsUsablePanelIcon(icon, 1) || icon.width() < 16 || icon.height() < 16) {
    return gfx::ImageSkia();
  }
  return icon;
}

// Draws a preloaded panel icon untinted. Returns false when the icon is not
// usable, so the caller draws its painted glyph instead.
bool DrawPanelIcon(gfx::Canvas* canvas,
                   const gfx::ImageSkia& icon,
                   const gfx::PointF& center,
                   int size) {
  if (!IsUsablePanelIcon(icon, size)) {
    return false;
  }
  const int x = static_cast<int>(std::lround(center.x() - size / 2.0f));
  const int y = static_cast<int>(std::lround(center.y() - size / 2.0f));
  canvas->DrawImageInt(icon, 0, 0, icon.width(), icon.height(), x, y, size,
                       size, /*filter=*/true);
  return true;
}

// Time left in the current minute, so the footer clock and the state refresh
// run once a minute instead of waking up every second.
base::TimeDelta DelayToNextClockMinute(base::Time now) {
  base::Time::Exploded exploded = {};
  now.LocalExplode(&exploded);
  const base::TimeDelta into_second = base::Milliseconds(
      (now - base::Time::UnixEpoch()).InMilliseconds() % 1000);
  return base::Seconds(60 - exploded.second) - into_second;
}

void DrawCircle(gfx::Canvas* canvas, const gfx::PointF& c, float r,
                SkColor color) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(color);
  canvas->DrawCircle(c, r, flags);
}

void DrawRoundRect(gfx::Canvas* canvas, const gfx::RectF& rect, float radius,
                   SkColor color) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(color);
  canvas->DrawRoundRect(rect, radius, flags);
}

void DrawRoundRectStroke(gfx::Canvas* canvas, const gfx::RectF& rect,
                         float radius, float width, SkColor color) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(width);
  flags.setColor(color);
  canvas->DrawRoundRect(rect, radius, flags);
}

void DrawArc(gfx::Canvas* canvas, const gfx::PointF& center, float radius,
             float start_angle, float sweep_angle, float stroke_width,
             SkColor color) {
  SkPathBuilder path;
  path.addArc(SkRect::MakeLTRB(center.x() - radius, center.y() - radius,
                               center.x() + radius, center.y() + radius),
              start_angle, sweep_angle);
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(stroke_width);
  flags.setStrokeCap(cc::PaintFlags::Cap::kRound_Cap);
  flags.setColor(color);
  canvas->DrawPath(path.detach(), flags);
}

void DrawLine(gfx::Canvas* canvas, const gfx::PointF& a, const gfx::PointF& b,
              float width, SkColor color) {
  SkPathBuilder path;
  path.moveTo(a.x(), a.y());
  path.lineTo(b.x(), b.y());
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(width);
  flags.setStrokeCap(cc::PaintFlags::Cap::kRound_Cap);
  flags.setColor(color);
  canvas->DrawPath(path.detach(), flags);
}

void DrawWifiGlyph(gfx::Canvas* canvas, const gfx::PointF& center, float scale,
                   float stroke, SkColor color) {
  DrawArc(canvas, gfx::PointF(center.x(), center.y() + 2.0f * scale),
          7.2f * scale, 225.0f, 90.0f, stroke, color);
  DrawArc(canvas, gfx::PointF(center.x(), center.y() + 2.0f * scale),
          4.3f * scale, 225.0f, 90.0f, stroke, color);
  DrawCircle(canvas, gfx::PointF(center.x(), center.y() + 4.2f * scale),
             1.3f * scale, color);
}

void DrawBluetoothGlyph(gfx::Canvas* canvas, const gfx::PointF& c, SkColor color) {
  const float w = 1.8f;
  DrawLine(canvas, gfx::PointF(c.x() - 4.0f, c.y() - 2.8f),
           gfx::PointF(c.x() + 4.0f, c.y() + 3.0f), w, color);
  DrawLine(canvas, gfx::PointF(c.x() - 4.0f, c.y() + 2.8f),
           gfx::PointF(c.x() + 4.0f, c.y() - 3.0f), w, color);
  DrawLine(canvas, gfx::PointF(c.x(), c.y() - 8.0f),
           gfx::PointF(c.x(), c.y() + 8.0f), w, color);
  DrawLine(canvas, gfx::PointF(c.x(), c.y() - 8.0f),
           gfx::PointF(c.x() + 4.0f, c.y() - 3.0f), w, color);
  DrawLine(canvas, gfx::PointF(c.x(), c.y() + 8.0f),
           gfx::PointF(c.x() + 4.0f, c.y() + 3.0f), w, color);
}

void DrawMoonGlyph(gfx::Canvas* canvas, const gfx::PointF& c, SkColor color) {
  SkPathBuilder crescent(SkPathFillType::kEvenOdd);
  crescent.addCircle(c.x(), c.y(), 9.0f);
  crescent.addCircle(c.x() + 4.2f, c.y() - 3.4f, 8.0f);
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(color);
  canvas->DrawPath(crescent.detach(), flags);
}

void DrawContrastGlyph(gfx::Canvas* canvas, const gfx::PointF& c,
                       SkColor color) {
  cc::PaintFlags ring;
  ring.setAntiAlias(true);
  ring.setStyle(cc::PaintFlags::kStroke_Style);
  ring.setStrokeWidth(2.0f);
  ring.setColor(color);
  canvas->DrawCircle(c, 8.0f, ring);

  SkPathBuilder half;
  half.addArc(SkRect::MakeLTRB(c.x() - 8.0f, c.y() - 8.0f, c.x() + 8.0f,
                               c.y() + 8.0f),
              -90.0f, 180.0f);
  half.close();
  cc::PaintFlags fill;
  fill.setAntiAlias(true);
  fill.setColor(color);
  canvas->DrawPath(half.detach(), fill);
}

void DrawGearGlyph(gfx::Canvas* canvas, const gfx::PointF& c, SkColor color) {
  cc::PaintFlags ring;
  ring.setAntiAlias(true);
  ring.setStyle(cc::PaintFlags::kStroke_Style);
  ring.setStrokeWidth(2.4f);
  ring.setColor(color);
  canvas->DrawCircle(c, 6.2f, ring);
  for (int i = 0; i < 8; ++i) {
    const double angle = i * 3.14159265358979323846 / 4.0;
    const float x0 = c.x() + std::cos(angle) * 6.8f;
    const float y0 = c.y() + std::sin(angle) * 6.8f;
    const float x1 = c.x() + std::cos(angle) * 9.6f;
    const float y1 = c.y() + std::sin(angle) * 9.6f;
    DrawLine(canvas, gfx::PointF(x0, y0), gfx::PointF(x1, y1), 2.2f, color);
  }
  DrawCircle(canvas, c, 2.2f, color);
}

void DrawSunGlyph(gfx::Canvas* canvas, const gfx::PointF& c, SkColor color) {
  DrawCircle(canvas, c, 4.0f, color);
  for (int i = 0; i < 8; ++i) {
    const double angle = i * 3.14159265358979323846 / 4.0;
    DrawLine(canvas,
             gfx::PointF(c.x() + std::cos(angle) * 6.5f,
                         c.y() + std::sin(angle) * 6.5f),
             gfx::PointF(c.x() + std::cos(angle) * 9.0f,
                         c.y() + std::sin(angle) * 9.0f),
             1.8f, color);
  }
}

void DrawSpeakerGlyph(gfx::Canvas* canvas, const gfx::PointF& c,
                      SkColor color) {
  SkPathBuilder body;
  body.moveTo(c.x() - 9.0f, c.y() - 3.0f);
  body.lineTo(c.x() - 5.0f, c.y() - 3.0f);
  body.lineTo(c.x(), c.y() - 7.5f);
  body.lineTo(c.x(), c.y() + 7.5f);
  body.lineTo(c.x() - 5.0f, c.y() + 3.0f);
  body.lineTo(c.x() - 9.0f, c.y() + 3.0f);
  body.close();
  cc::PaintFlags fill;
  fill.setAntiAlias(true);
  fill.setColor(color);
  canvas->DrawPath(body.detach(), fill);
  DrawArc(canvas, gfx::PointF(c.x() + 1.0f, c.y()), 6.0f, -45.0f, 90.0f, 1.7f,
          color);
  DrawArc(canvas, gfx::PointF(c.x() + 1.0f, c.y()), 10.0f, -45.0f, 90.0f, 1.7f,
          color);
}

void DrawPlayPauseGlyph(gfx::Canvas* canvas, const gfx::PointF& c, bool playing,
                        SkColor color) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(color);
  if (playing) {
    canvas->DrawRoundRect(gfx::RectF(c.x() - 6.0f, c.y() - 7.0f, 4.0f, 14.0f),
                          1.2f, flags);
    canvas->DrawRoundRect(gfx::RectF(c.x() + 2.0f, c.y() - 7.0f, 4.0f, 14.0f),
                          1.2f, flags);
    return;
  }
  SkPathBuilder triangle;
  triangle.moveTo(c.x() - 5.0f, c.y() - 8.0f);
  triangle.lineTo(c.x() + 8.0f, c.y());
  triangle.lineTo(c.x() - 5.0f, c.y() + 8.0f);
  triangle.close();
  canvas->DrawPath(triangle.detach(), flags);
}

void DrawSkipGlyph(gfx::Canvas* canvas, const gfx::PointF& c, bool forward,
                   SkColor color) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(color);
  const float dir = forward ? 1.0f : -1.0f;
  for (int i = 0; i < 2; ++i) {
    const float offset = i == 0 ? -4.5f : 2.5f;
    SkPathBuilder triangle;
    triangle.moveTo(c.x() + dir * (offset - 4.0f), c.y() - 6.5f);
    triangle.lineTo(c.x() + dir * (offset + 5.0f + 1.5f), c.y());
    triangle.lineTo(c.x() + dir * (offset - 4.0f), c.y() + 6.5f);
    triangle.close();
    canvas->DrawPath(triangle.detach(), flags);
  }
  canvas->DrawRoundRect(
      gfx::RectF(c.x() + dir * 8.5f - 1.0f, c.y() - 7.0f, 2.0f, 14.0f), 1.0f,
      flags);
}

// The album tile of the media row: a rounded violet tile with two light
// mountain shapes, like the KibaOS music artwork in the mockup.
void DrawAlbumArt(gfx::Canvas* canvas, const gfx::RectF& rect) {
  DrawRoundRect(canvas, rect, 14.0f, kAlbumFill);
  const float inset = 5.0f;
  SkPathBuilder back;
  back.moveTo(rect.x() + inset, rect.bottom() - inset);
  back.lineTo(rect.x() + rect.width() * 0.40f, rect.y() + rect.height() * 0.38f);
  back.lineTo(rect.x() + rect.width() * 0.66f, rect.bottom() - inset);
  back.close();
  cc::PaintFlags back_flags;
  back_flags.setAntiAlias(true);
  back_flags.setColor(kAlbumHillLow);
  canvas->DrawPath(back.detach(), back_flags);

  SkPathBuilder front;
  front.moveTo(rect.x() + rect.width() * 0.30f, rect.bottom() - inset);
  front.lineTo(rect.x() + rect.width() * 0.66f, rect.y() + rect.height() * 0.50f);
  front.lineTo(rect.right() - inset, rect.bottom() - inset);
  front.close();
  cc::PaintFlags front_flags;
  front_flags.setAntiAlias(true);
  front_flags.setColor(kAlbumHill);
  canvas->DrawPath(front.detach(), front_flags);
}

void DrawMusicNoteGlyph(gfx::Canvas* canvas,
                        const gfx::PointF& c,
                        SkColor color) {
  DrawCircle(canvas, gfx::PointF(c.x() - 5.0f, c.y() + 6.5f), 3.6f, color);
  DrawCircle(canvas, gfx::PointF(c.x() + 5.0f, c.y() + 4.0f), 3.6f, color);
  DrawLine(canvas, gfx::PointF(c.x() - 1.6f, c.y() + 6.5f),
           gfx::PointF(c.x() - 1.6f, c.y() - 8.5f), 1.9f, color);
  DrawLine(canvas, gfx::PointF(c.x() + 8.4f, c.y() + 4.0f),
           gfx::PointF(c.x() + 8.4f, c.y() - 10.5f), 1.9f, color);
  DrawLine(canvas, gfx::PointF(c.x() - 1.6f, c.y() - 8.5f),
           gfx::PointF(c.x() + 8.4f, c.y() - 10.5f), 2.0f, color);
}

void DrawBatteryGlyph(gfx::Canvas* canvas, const gfx::PointF& c,
                      SkColor color) {
  const gfx::RectF body(c.x() - 8.0f, c.y() - 4.0f, 15.0f, 8.0f);
  DrawRoundRectStroke(canvas, body, 2.5f, 1.4f, color);
  DrawRoundRect(canvas, gfx::RectF(body.x() + 2.0f, body.y() + 2.0f, 7.5f, 4.0f),
                1.2f, color);
  DrawRoundRect(canvas, gfx::RectF(body.right() + 1.0f, c.y() - 2.0f, 2.0f, 4.0f),
                1.0f, color);
}

}  // namespace

ControlCenterView::ControlCenterView() {
  SetPreferredSize(gfx::Size(kPanelWidth, kPanelHeight));
  SetAccessibleName(u"Quick settings");
  UpdateFooterClock();
  LoadPanelIcons();

  // Observe the color mode so the panel repaints with the other palette when
  // dark mode is toggled from Settings or elsewhere while the panel is open.
  if (DarkLightModeControllerImpl* controller =
          DarkLightModeControllerImpl::Get()) {
    color_mode_controller_ = controller;
    color_mode_controller_->AddObserver(this);
    observing_color_mode_ = true;
  }

  if (PowerStatus::IsInitialized()) {
    PowerStatus::Get()->AddObserver(this);
  }
  if (chromeos::PowerManagerClient* power_manager =
          chromeos::PowerManagerClient::Get()) {
    power_manager->AddObserver(this);
    observing_power_manager_ = true;
  }
  if (CrasAudioHandler* audio_handler = CrasAudioHandler::Get()) {
    audio_handler->AddAudioObserver(this);
    observing_audio_ = true;
  }
  if (message_center::MessageCenter* message_center =
          message_center::MessageCenter::Get()) {
    message_center->AddObserver(this);
  }
  if (NetworkHandler::IsInitialized()) {
    if (NetworkStateHandler* handler =
            NetworkHandler::Get()->network_state_handler()) {
      handler->AddObserver(this);
      observing_network_ = true;
    }
  }

  if (Shell::HasInstance() && Shell::Get()->bluetooth_state_cache()) {
    bluetooth_state_ =
        Shell::Get()->bluetooth_state_cache()->system_state();
    bluetooth_on_ =
        bluetooth_config::IsBluetoothEnabledOrEnabling(bluetooth_state_);
  }
  GetBluetoothConfigService(
      bluetooth_config_remote_.BindNewPipeAndPassReceiver());
  bluetooth_config_remote_->ObserveSystemProperties(
      bluetooth_properties_observer_.BindNewPipeAndPassRemote());

  RefreshPlatformState();
  media_controller_.Start(this);
  ScheduleMinuteUpdate();
}

ControlCenterView::~ControlCenterView() {
  minute_timer_.Stop();
  media_controller_.Stop();
  if (observing_color_mode_ && color_mode_controller_ &&
      DarkLightModeControllerImpl::Get() == color_mode_controller_) {
    color_mode_controller_->RemoveObserver(this);
  }
  observing_color_mode_ = false;
  if (PowerStatus::IsInitialized()) {
    PowerStatus::Get()->RemoveObserver(this);
  }
  if (observing_power_manager_) {
    if (chromeos::PowerManagerClient* power_manager =
            chromeos::PowerManagerClient::Get()) {
      power_manager->RemoveObserver(this);
    }
    observing_power_manager_ = false;
  }
  if (observing_audio_) {
    if (CrasAudioHandler* audio_handler = CrasAudioHandler::Get()) {
      audio_handler->RemoveAudioObserver(this);
    }
    observing_audio_ = false;
  }
  if (message_center::MessageCenter* message_center =
          message_center::MessageCenter::Get()) {
    message_center->RemoveObserver(this);
  }
  if (observing_network_ && NetworkHandler::IsInitialized()) {
    if (NetworkStateHandler* handler =
            NetworkHandler::Get()->network_state_handler()) {
      handler->RemoveObserver(this);
    }
  }
}

gfx::Size ControlCenterView::CalculatePreferredSize(
    const views::SizeBounds& available_size) const {
  return gfx::Size(kPanelWidth, kPanelHeight);
}

void ControlCenterView::LoadPanelIcons() {
  icons_.wifi = LoadPanelIcon("network-wireless-symbolic");
  icons_.bluetooth = LoadPanelIcon("bluetooth-symbolic");
  icons_.dnd = LoadPanelIcon("notifications-disabled-symbolic");
  icons_.dark_mode = LoadPanelIcon("dark-mode-symbolic");
  icons_.settings = LoadPanelIcon("preferences-system-symbolic");
  icons_.brightness = LoadPanelIcon("display-brightness-symbolic");
  icons_.volume = LoadPanelIcon("audio-volume-high-symbolic");
  icons_.media_previous = LoadPanelIcon("media-skip-backward-symbolic");
  icons_.media_play = LoadPanelIcon("media-playback-start-symbolic");
  icons_.media_pause = LoadPanelIcon("media-playback-pause-symbolic");
  icons_.media_next = LoadPanelIcon("media-skip-forward-symbolic");
  icons_.battery = LoadPanelIcon("battery-good-symbolic");
  icons_.network = LoadPanelIcon("network-wireless-symbolic");
}

void ControlCenterView::OnMinuteTimer() {
  const std::u16string old_clock = footer_clock_;
  UpdateFooterClock();
  if (footer_clock_ != old_clock) {
    SchedulePaint();
  }
  RefreshPlatformState();
  ScheduleMinuteUpdate();
}

void ControlCenterView::ScheduleMinuteUpdate() {
  minute_timer_.Start(FROM_HERE, DelayToNextClockMinute(base::Time::Now()),
                      this, &ControlCenterView::OnMinuteTimer);
}

void ControlCenterView::UpdateFooterClock() {
  const base::Time now = base::Time::Now();
  footer_clock_ = base::TimeFormatShortDate(now) + u" \u2022 " +
                  base::TimeFormatTimeOfDay(now);
}

void ControlCenterView::UpdateFooterBattery() {
  if (!PowerStatus::IsInitialized() ||
      !PowerStatus::Get()->IsBatteryPresent()) {
    footer_battery_ = u"--%";
    return;
  }
  footer_battery_ = base::NumberToString16(
                        PowerStatus::Get()->GetRoundedBatteryPercent()) +
                    u"%";
}

void ControlCenterView::UpdateFooterNetwork() {
  // Plain words that say what the user can do next: turn Wi-Fi on, or pick a
  // network when Wi-Fi is already on.
  footer_network_ = wifi_on_ ? u"No internet" : u"Wi-Fi off";
  if (!NetworkHandler::IsInitialized()) {
    return;
  }
  NetworkStateHandler* handler =
      NetworkHandler::Get()->network_state_handler();
  if (!handler) {
    return;
  }
  const NetworkState* network = handler->DefaultNetwork();
  if (!network) {
    return;
  }
  if (network->IsConnectedState()) {
    footer_network_ = u"Online";
  } else if (network->IsConnectingState()) {
    footer_network_ = u"Connecting...";
  }
}

void ControlCenterView::UpdateWiFiState() {
  wifi_on_ = false;
  if (!NetworkHandler::IsInitialized()) {
    return;
  }
  NetworkStateHandler* handler =
      NetworkHandler::Get()->network_state_handler();
  if (!handler) {
    return;
  }
  const NetworkStateHandler::TechnologyState state =
      handler->GetTechnologyState(NetworkTypePattern::WiFi());
  wifi_on_ = state == NetworkStateHandler::TECHNOLOGY_ENABLED ||
             state == NetworkStateHandler::TECHNOLOGY_ENABLING;
}

void ControlCenterView::UpdateDndState() {
  dnd_on_ = false;
  if (message_center::MessageCenter* message_center =
          message_center::MessageCenter::Get()) {
    dnd_on_ = message_center->IsQuietMode();
  }
}

void ControlCenterView::UpdateDarkModeState() {
  dark_mode_on_ = false;
  // IsDarkModeEnabled() reads the Shell session, so skip it during shutdown.
  if (DarkLightModeControllerImpl* controller =
          DarkLightModeControllerImpl::Get()) {
    if (Shell::HasInstance() && Shell::Get()->session_controller()) {
      dark_mode_on_ = controller->IsDarkModeEnabled();
    }
  }
}

void ControlCenterView::RefreshPlatformState() {
  const std::u16string old_battery = footer_battery_;
  const std::u16string old_network = footer_network_;
  const bool old_wifi = wifi_on_;
  const bool old_dnd = dnd_on_;
  const bool old_dark = dark_mode_on_;

  UpdateFooterBattery();
  UpdateWiFiState();
  UpdateFooterNetwork();
  UpdateDndState();
  UpdateDarkModeState();
  const bool volume_changed = UpdateVolumeState();
  if (!brightness_known_) {
    RequestBrightnessState();
  }

  if (old_battery != footer_battery_ || old_network != footer_network_ ||
      old_wifi != wifi_on_ || old_dnd != dnd_on_ ||
      old_dark != dark_mode_on_ || volume_changed) {
    SchedulePaint();
  }
}

bool ControlCenterView::UpdateVolumeState() {
  // Do not fight the pointer while its drag is setting the value.
  if (dragging_ == DragTarget::kVolume) {
    return false;
  }
  CrasAudioHandler* audio_handler = CrasAudioHandler::Get();
  if (!audio_handler) {
    return false;
  }
  const double value = std::clamp(
      audio_handler->GetOutputVolumePercent() / 100.0, 0.0, 1.0);
  if (std::abs(value - volume_) <= kSliderEpsilon) {
    return false;
  }
  volume_ = value;
  return true;
}

bool ControlCenterView::UpdateBrightnessFromPercent(double percent) {
  // Do not fight the pointer while its drag is setting the value.
  if (dragging_ == DragTarget::kBrightness) {
    return false;
  }
  const double value = std::clamp(percent / 100.0, 0.0, 1.0);
  if (std::abs(value - brightness_) <= kSliderEpsilon) {
    return false;
  }
  brightness_ = value;
  return true;
}

void ControlCenterView::RequestBrightnessState() {
  if (brightness_request_pending_ || !Shell::HasInstance()) {
    return;
  }
  BrightnessControlDelegate* delegate =
      Shell::Get()->brightness_control_delegate();
  if (!delegate) {
    return;
  }
  brightness_request_pending_ = true;
  delegate->GetBrightnessPercent(base::BindOnce(
      &ControlCenterView::OnBrightnessPercent,
      weak_factory_.GetWeakPtr()));
}

void ControlCenterView::OnBrightnessPercent(std::optional<double> percent) {
  brightness_request_pending_ = false;
  if (!percent.has_value()) {
    return;
  }
  brightness_known_ = true;
  if (UpdateBrightnessFromPercent(*percent)) {
    SchedulePaint();
  }
}

void ControlCenterView::OnPowerStatusChanged() {
  RefreshPlatformState();
}

void ControlCenterView::OnOutputNodeVolumeChanged(uint64_t /*node_id*/,
                                                  int /*volume*/) {
  if (UpdateVolumeState()) {
    SchedulePaint();
  }
}

void ControlCenterView::OnOutputMuteChanged(bool /*mute_on*/) {
  if (UpdateVolumeState()) {
    SchedulePaint();
  }
}

void ControlCenterView::OnAudioNodesChanged() {
  if (UpdateVolumeState()) {
    SchedulePaint();
  }
}

void ControlCenterView::OnActiveOutputNodeChanged() {
  if (UpdateVolumeState()) {
    SchedulePaint();
  }
}

void ControlCenterView::ScreenBrightnessChanged(
    const power_manager::BacklightBrightnessChange& change) {
  brightness_known_ = true;
  if (UpdateBrightnessFromPercent(change.percent())) {
    SchedulePaint();
  }
}

void ControlCenterView::OnQuietModeChanged(bool in_quiet_mode) {
  if (dnd_on_ == in_quiet_mode) {
    return;
  }
  dnd_on_ = in_quiet_mode;
  SchedulePaint();
}

void ControlCenterView::NetworkListChanged() {
  RefreshPlatformState();
}

void ControlCenterView::DeviceListChanged() {
  RefreshPlatformState();
}

void ControlCenterView::DefaultNetworkChanged(const NetworkState* /*network*/) {
  RefreshPlatformState();
}

void ControlCenterView::NetworkConnectionStateChanged(
    const NetworkState* /*network*/) {
  RefreshPlatformState();
}

void ControlCenterView::OnShuttingDown() {
  observing_network_ = false;
}

void ControlCenterView::OnPropertiesUpdated(
    bluetooth_config::mojom::BluetoothSystemPropertiesPtr properties) {
  if (!properties) {
    return;
  }
  const bool old_on = bluetooth_on_;
  bluetooth_state_ = properties->system_state;
  bluetooth_modifiable_ =
      properties->modification_state ==
      bluetooth_config::mojom::BluetoothModificationState::kCanModifyBluetooth;
  bluetooth_on_ =
      bluetooth_config::IsBluetoothEnabledOrEnabling(bluetooth_state_);
  if (old_on != bluetooth_on_) {
    SchedulePaint();
  }
}

void ControlCenterView::OnKibaMediaChanged() {
  SchedulePaint();
}

void ControlCenterView::OnColorModeChanged(bool dark_mode_enabled) {
  if (dark_mode_on_ == dark_mode_enabled) {
    return;
  }
  dark_mode_on_ = dark_mode_enabled;
  SchedulePaint();
}

void ControlCenterView::OnPaint(gfx::Canvas* canvas) {
  const gfx::RectF bounds(0.0f, 0.0f, kPanelWidth, kPanelHeight);
  const PanelPalette p = MakePanelPalette(dark_mode_on_);

  // Opaque Material 3 panel with a hairline outline. The same layout paints
  // light and dark surfaces.
  DrawRoundRect(canvas, bounds, kPanelRadius, p.panel);
  DrawRoundRectStroke(canvas,
                      gfx::RectF(0.5f, 0.5f, bounds.width() - 1.0f,
                                 bounds.height() - 1.0f),
                      kPanelRadius - 0.5f, 1.0f, p.outline);

  const gfx::FontList tile_font = gfx::FontList().DeriveWithSizeDelta(-1);
  const gfx::FontList title_font = gfx::FontList().DeriveWithSizeDelta(1);
  const gfx::FontList footer_font = gfx::FontList().DeriveWithSizeDelta(-2);
  const int flags = gfx::Canvas::TEXT_ALIGN_CENTER |
                    gfx::Canvas::NO_SUBPIXEL_RENDERING;

  // Quick-setting tiles. Labels use sentence case, like the rest of the
  // desktop; "Do Not Disturb" keeps its name.
  const char16_t* labels[] = {u"Wi-Fi", u"Bluetooth", u"Do Not Disturb",
                              u"Dark mode", u"Settings"};
  const bool active[] = {wifi_on_, bluetooth_on_, dnd_on_, dark_mode_on_, false};
  for (int i = 0; i < 5; ++i) {
    const int x = kTileLeft + i * (kTileSize + kTileGap);
    const gfx::RectF tile(x, kTileTop, kTileSize, kTileSize);
    const gfx::PointF center(x + kTileSize / 2.0f,
                             kTileTop + kTileSize / 2.0f);

    // Inactive tiles are a soft container with a contrast glyph. An active
    // toggle switches to the blue fill with a white glyph.
    SkColor glyph_color = p.text;
    if (active[i]) {
      DrawRoundRect(canvas, tile, kTileRadius, p.active_fill);
      glyph_color = SK_ColorWHITE;
    } else {
      DrawRoundRect(canvas, tile, kTileRadius, p.tile);
    }

    // An inactive tile on a light surface draws the preloaded icon pack glyph
    // (Colloid by default), with the painted glyph as fallback. An active tile
    // has a white glyph on the blue fill, and a dark surface draws the painted
    // light glyph; the pack glyph is not recolored, so it is not used there.
    const gfx::ImageSkia* const tile_icons[] = {
        &icons_.wifi, &icons_.bluetooth, &icons_.dnd, &icons_.dark_mode,
        &icons_.settings};
    if (!active[i] && p.use_pack_icons &&
        DrawPanelIcon(canvas, *tile_icons[i], center, 38)) {
      // The icon pack supplied the glyph.
    } else {
      switch (i) {
        case 0:
          DrawWifiGlyph(canvas, gfx::PointF(center.x(), center.y() - 2.0f),
                        1.55f, 2.4f, glyph_color);
          break;
        case 1:
          DrawBluetoothGlyph(canvas, center, glyph_color);
          break;
        case 2:
          DrawMoonGlyph(canvas, center, glyph_color);
          break;
        case 3:
          DrawContrastGlyph(canvas, center, glyph_color);
          break;
        case 4:
          DrawGearGlyph(canvas, center, glyph_color);
          break;
      }
    }

    canvas->DrawStringRectWithFlags(
        labels[i], tile_font, p.text,
        gfx::Rect(x - 6, kTileLabelTop, kTileSize + 12, kTileLabelHeight),
        flags);
  }

  // Sliders.
  const double values[] = {brightness_, volume_};
  const int row_ys[] = {kBrightnessRowY, kVolumeRowY};
  for (int i = 0; i < 2; ++i) {
    const float cy = static_cast<float>(row_ys[i]);
    const gfx::ImageSkia& slider_icon =
        i == 0 ? icons_.brightness : icons_.volume;
    const bool drew_slider_icon =
        p.use_pack_icons &&
        DrawPanelIcon(canvas, slider_icon, gfx::PointF(kSliderIconX, cy), 24);
    if (!drew_slider_icon) {
      if (i == 0) {
        DrawSunGlyph(canvas, gfx::PointF(kSliderIconX, cy), p.text);
      } else {
        DrawSpeakerGlyph(canvas, gfx::PointF(kSliderIconX, cy), p.text);
      }
    }

    const gfx::RectF track(kSliderLeft, cy - kTrackHeight / 2.0f, kSliderWidth,
                           kTrackHeight);
    DrawRoundRect(canvas, track, kTrackHeight / 2.0f, p.track);

    const float fill_width =
        std::max(kTrackHeight, static_cast<float>(values[i]) * kSliderWidth);
    if (values[i] > 0.0) {
      DrawRoundRect(canvas,
                    gfx::RectF(kSliderLeft, track.y(), fill_width, kTrackHeight),
                    kTrackHeight / 2.0f, p.accent);
    }

    const float thumb_x =
        kSliderLeft + static_cast<float>(values[i]) * kSliderWidth;
    // A soft neutral shadow separates the white thumb from the blue fill.
    DrawCircle(canvas, gfx::PointF(thumb_x, cy + 1.0f), kThumbRadius + 2.0f,
               SkColorSetARGB(0x26, 0x1F, 0x1F, 0x1F));
    DrawCircle(canvas, gfx::PointF(thumb_x, cy), kThumbRadius + 1.0f,
               p.accent);
    DrawCircle(canvas, gfx::PointF(thumb_x, cy), kThumbRadius,
               SK_ColorWHITE);
  }

  // Media row: a soft rounded card holds the artwork, the active media player
  // and the transport buttons. With no player it shows a friendly hint.
  DrawRoundRect(canvas,
                gfx::RectF(kMediaCardLeft, kMediaCardTop, kMediaCardWidth,
                           kMediaCardHeight),
                kMediaCardRadius, p.card);
  const gfx::RectF art(kMediaArtLeft, kMediaTop, kMediaArtSize,
                       kMediaArtSize);
  // Draw the artwork only when its rect is non-empty and inside the panel.
  if (art.width() > 0.0f && art.height() > 0.0f && art.x() >= 0.0f &&
      art.y() >= 0.0f && art.right() <= bounds.width() &&
      art.bottom() <= bounds.height()) {
    DrawAlbumArt(canvas, art);
    DrawMusicNoteGlyph(canvas, art.CenterPoint(), SK_ColorWHITE);
  }

  const KibaMediaController::Track& media = media_controller_.track();
  if (media.available) {
    canvas->DrawStringRectWithFlags(
        media.title, title_font, p.text,
        gfx::Rect(102, kMediaTop + 6, 172, 22),
        gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);
    canvas->DrawStringRectWithFlags(
        media.artist, footer_font, p.muted,
        gfx::Rect(102, kMediaTop + 29, 172, 18),
        gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);

    const bool drew_previous =
        p.use_pack_icons &&
        DrawPanelIcon(canvas, icons_.media_previous,
                      gfx::PointF(kPrevButtonX, kMediaCenterY), 22);
    if (!drew_previous) {
      DrawSkipGlyph(canvas, gfx::PointF(kPrevButtonX, kMediaCenterY), false,
                    p.text);
    }
    const bool drew_play =
        p.use_pack_icons &&
        DrawPanelIcon(canvas,
                      media.playing ? icons_.media_pause : icons_.media_play,
                      gfx::PointF(kPlayButtonX, kMediaCenterY), 24);
    if (!drew_play) {
      DrawPlayPauseGlyph(canvas, gfx::PointF(kPlayButtonX, kMediaCenterY),
                         media.playing, p.text);
    }
    const bool drew_next =
        p.use_pack_icons &&
        DrawPanelIcon(canvas, icons_.media_next,
                      gfx::PointF(kNextButtonX, kMediaCenterY), 22);
    if (!drew_next) {
      DrawSkipGlyph(canvas, gfx::PointF(kNextButtonX, kMediaCenterY), true,
                    p.text);
    }
  } else {
    // Empty state: say what is happening and what the user can do.
    canvas->DrawStringRectWithFlags(
        u"Nothing is playing", footer_font, p.text,
        gfx::Rect(102, kMediaTop + 12, 240, 18),
        gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);
    canvas->DrawStringRectWithFlags(
        u"Start music in an app to see it here.", footer_font, p.muted,
        gfx::Rect(102, kMediaTop + 30, 240, 18),
        gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);
  }

  // Footer.
  DrawRoundRect(canvas,
                gfx::RectF(18.0f, kFooterLineY, kPanelWidth - 36.0f, 1.0f),
                0.5f, p.line);

  const float fy = static_cast<float>(kFooterCenterY);
  const bool drew_battery =
      p.use_pack_icons &&
      DrawPanelIcon(canvas, icons_.battery, gfx::PointF(38.0f, fy), 20);
  if (!drew_battery) {
    DrawBatteryGlyph(canvas, gfx::PointF(38.0f, fy), p.text);
  }
  canvas->DrawStringRectWithFlags(
      footer_battery_, footer_font, p.text,
      gfx::Rect(52, kFooterCenterY - 9, 40, 18),
      gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);

  DrawRoundRect(canvas, gfx::RectF(102.0f, fy - 9.0f, 1.0f, 18.0f), 0.5f,
                p.line);

  const bool drew_network =
      p.use_pack_icons &&
      DrawPanelIcon(canvas, icons_.network, gfx::PointF(124.0f, fy - 1.0f),
                    18);
  if (!drew_network) {
    DrawWifiGlyph(canvas, gfx::PointF(124.0f, fy - 1.0f), 1.05f, 1.8f, p.text);
  }
  canvas->DrawStringRectWithFlags(
      footer_network_, footer_font, p.text,
      gfx::Rect(137, kFooterCenterY - 9, 80, 18),
      gfx::Canvas::TEXT_ALIGN_LEFT | gfx::Canvas::NO_SUBPIXEL_RENDERING);

  DrawRoundRect(canvas, gfx::RectF(226.0f, fy - 9.0f, 1.0f, 18.0f), 0.5f,
                p.line);

  canvas->DrawStringRectWithFlags(
      footer_clock_, footer_font, p.text,
      gfx::Rect(238, kFooterCenterY - 9, 188, 18),
      gfx::Canvas::TEXT_ALIGN_RIGHT | gfx::Canvas::NO_SUBPIXEL_RENDERING);
}

void ControlCenterView::SetSliderFromX(DragTarget target, int x,
                                       bool notify_platform) {
  const double value =
      std::clamp((x - kSliderLeft) / static_cast<double>(kSliderWidth), 0.0,
                 1.0);
  if (target == DragTarget::kBrightness) {
    brightness_ = value;
    if (notify_platform) {
      ApplyBrightness();
    }
  } else if (target == DragTarget::kVolume) {
    volume_ = value;
    if (notify_platform) {
      ApplyVolume();
    }
  }
  SchedulePaint();
}

void ControlCenterView::ApplyBrightness() {
  if (!Shell::HasInstance()) {
    return;
  }
  BrightnessControlDelegate* delegate =
      Shell::Get()->brightness_control_delegate();
  if (!delegate) {
    return;
  }
  delegate->SetBrightnessPercent(
      std::max(1.0, brightness_ * 100.0), /*gradual=*/true,
      BrightnessControlDelegate::BrightnessChangeSource::kQuickSettings);
}

void ControlCenterView::ApplyVolume() {
  CrasAudioHandler* handler = CrasAudioHandler::Get();
  if (!handler) {
    return;
  }
  const int level = static_cast<int>(std::lround(volume_ * 100.0));
  handler->SetOutputVolumePercent(level);
  // Match the system tray: silence mutes, and raising the level unmutes.
  if (level == 0) {
    handler->SetOutputMute(/*mute_on=*/true);
  } else if (handler->IsOutputMuted() &&
             level > handler->GetOutputDefaultVolumeMuteThreshold()) {
    handler->SetOutputMute(/*mute_on=*/false);
  }
}

void ControlCenterView::SetWiFiEnabled(bool enabled) {
  if (!NetworkHandler::IsInitialized()) {
    return;
  }
  NetworkStateHandler* handler =
      NetworkHandler::Get()->network_state_handler();
  TechnologyStateController* controller =
      NetworkHandler::Get()->technology_state_controller();
  if (!handler || !controller) {
    return;
  }
  const NetworkStateHandler::TechnologyState state =
      handler->GetTechnologyState(NetworkTypePattern::WiFi());
  if (state == NetworkStateHandler::TECHNOLOGY_UNAVAILABLE ||
      state == NetworkStateHandler::TECHNOLOGY_PROHIBITED ||
      state == NetworkStateHandler::TECHNOLOGY_UNINITIALIZED) {
    return;
  }
  controller->SetTechnologiesEnabled(NetworkTypePattern::WiFi(), enabled,
                                     network_handler::ErrorCallback());
  RefreshPlatformState();
}

void ControlCenterView::SetBluetoothEnabled(bool enabled) {
  if (!bluetooth_modifiable_ ||
      bluetooth_state_ ==
          bluetooth_config::mojom::BluetoothSystemState::kUnavailable ||
      !bluetooth_config_remote_.is_bound()) {
    return;
  }
  bluetooth_config_remote_->SetBluetoothEnabledState(enabled);
}

void ControlCenterView::ToggleTile(int index) {
  switch (index) {
    case 0:
      SetWiFiEnabled(!wifi_on_);
      break;
    case 1:
      SetBluetoothEnabled(!bluetooth_on_);
      break;
    case 2:
      if (message_center::MessageCenter* message_center =
              message_center::MessageCenter::Get()) {
        message_center->SetQuietMode(!dnd_on_);
      }
      RefreshPlatformState();
      break;
    case 3:
      // ToggleColorMode() writes to the active user pref service, so only
      // call it when the session has one. Toggling without one dereferences
      // a null pref service.
      if (Shell::HasInstance() && Shell::Get()->session_controller() &&
          Shell::Get()->session_controller()->GetActivePrefService()) {
        if (DarkLightModeControllerImpl* controller =
                DarkLightModeControllerImpl::Get()) {
          controller->ToggleColorMode();
        }
      }
      RefreshPlatformState();
      break;
    case 4:
      // Settings is an action tile, not a toggle.
      kibaos::OpenKibaApp(kibaos::KibaApp::kSettings);
      return;
  }
  SchedulePaint();
}

bool ControlCenterView::OnMousePressed(const ui::MouseEvent& event) {
  if (!event.IsOnlyLeftMouseButton()) {
    return views::View::OnMousePressed(event);
  }
  const gfx::Point p = event.location();

  // Tiles and labels.
  for (int i = 0; i < 5; ++i) {
    const int x = kTileLeft + i * (kTileSize + kTileGap);
    if (gfx::Rect(x, kTileTop, kTileSize, kTileLabelTop + kTileLabelHeight -
                                            kTileTop)
            .Contains(p)) {
      ToggleTile(i);
      return true;
    }
  }

  // Media transport buttons, active only when a player is shown.
  if (media_controller_.track().available) {
    if (gfx::Rect(kPrevButtonX - 18, kMediaCenterY - 18, 36, 36).Contains(p)) {
      media_controller_.Previous();
      return true;
    }
    if (gfx::Rect(kPlayButtonX - 18, kMediaCenterY - 18, 36, 36).Contains(p)) {
      media_controller_.PlayPause();
      return true;
    }
    if (gfx::Rect(kNextButtonX - 18, kMediaCenterY - 18, 36, 36).Contains(p)) {
      media_controller_.Next();
      return true;
    }
  }

  // Slider tracks, with a generous vertical hit region.
  if (std::abs(p.y() - kBrightnessRowY) <= 16) {
    dragging_ = DragTarget::kBrightness;
    SetSliderFromX(dragging_, p.x(), /*notify_platform=*/true);
    return true;
  }
  if (std::abs(p.y() - kVolumeRowY) <= 16) {
    dragging_ = DragTarget::kVolume;
    SetSliderFromX(dragging_, p.x(), /*notify_platform=*/true);
    return true;
  }

  return views::View::OnMousePressed(event);
}

bool ControlCenterView::OnMouseDragged(const ui::MouseEvent& event) {
  if (dragging_ != DragTarget::kNone) {
    SetSliderFromX(dragging_, event.location().x(), /*notify_platform=*/true);
    return true;
  }
  return views::View::OnMouseDragged(event);
}

void ControlCenterView::OnMouseReleased(const ui::MouseEvent& event) {
  if (dragging_ != DragTarget::kNone) {
    // Use the release position as the final value in case the last drag event
    // was dropped at the widget edge.
    SetSliderFromX(dragging_, event.location().x(), /*notify_platform=*/true);
    dragging_ = DragTarget::kNone;
    return;
  }
  views::View::OnMouseReleased(event);
}

void ControlCenterView::OnMouseCaptureLost() {
  // A lost capture ends the drag. Without this the view would keep ignoring
  // platform slider updates because dragging_ would stay set.
  dragging_ = DragTarget::kNone;
  views::View::OnMouseCaptureLost();
}

}  // namespace ash
