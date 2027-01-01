// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/settings/display_page.h"

#include <cmath>
#include <memory>
#include <optional>
#include <utility>

#include "ash/public/cpp/night_light_controller.h"
#include "ash/shell.h"
#include "ash/system/night_light/night_light_controller_impl.h"
#include "base/functional/bind.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "cc/paint/paint_flags.h"
#include "ash/style/switch.h"
#include "lumen/settings/settings_common.h"
#include "third_party/skia/include/core/SkColor.h"
#include "third_party/skia/include/core/SkPathBuilder.h"
#include "third_party/skia/include/core/SkRect.h"
#include "ui/display/display.h"
#include "ui/display/manager/display_manager.h"
#include "ui/display/screen.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/gfx/geometry/size.h"
#include "ui/views/background.h"
#include "ui/views/layout/box_layout_view.h"

namespace kibaos::settings {

namespace {

// Small line glyphs in the same painted style as the control center glyphs,
// so the page has icons without loading any image.
enum class Glyph { kScreen, kSun, kMirror };

void PaintCircle(gfx::Canvas* canvas,
                 const gfx::PointF& c,
                 float r,
                 SkColor color) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setColor(color);
  canvas->DrawCircle(c, r, flags);
}

void PaintStrokeRect(gfx::Canvas* canvas,
                     const gfx::RectF& rect,
                     float radius,
                     float width,
                     SkColor color) {
  cc::PaintFlags flags;
  flags.setAntiAlias(true);
  flags.setStyle(cc::PaintFlags::kStroke_Style);
  flags.setStrokeWidth(width);
  flags.setColor(color);
  canvas->DrawRoundRect(rect, radius, flags);
}

void PaintLine(gfx::Canvas* canvas,
               const gfx::PointF& a,
               const gfx::PointF& b,
               float width,
               SkColor color) {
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

}  // namespace

class GlyphView : public views::View {
  METADATA_HEADER(GlyphView, views::View)

 public:
  GlyphView(Glyph glyph, SkColor color) : glyph_(glyph), color_(color) {
    SetPreferredSize(gfx::Size(22, 22));
    SetCanProcessEventsWithinSubtree(false);
  }

  void SetColor(SkColor color) {
    if (color_ != color) {
      color_ = color;
      SchedulePaint();
    }
  }

  void OnPaint(gfx::Canvas* canvas) override {
    const gfx::Rect bounds = GetLocalBounds();
    const float cx = bounds.width() / 2.0f;
    const float cy = bounds.height() / 2.0f;
    switch (glyph_) {
      case Glyph::kScreen:
        PaintStrokeRect(canvas, gfx::RectF(cx - 9.0f, cy - 7.0f, 18.0f, 11.0f),
                        2.0f, 1.8f, color_);
        PaintLine(canvas, gfx::PointF(cx, cy + 4.0f),
                  gfx::PointF(cx, cy + 8.0f), 1.8f, color_);
        PaintLine(canvas, gfx::PointF(cx - 4.5f, cy + 8.0f),
                  gfx::PointF(cx + 4.5f, cy + 8.0f), 1.8f, color_);
        break;
      case Glyph::kSun:
        PaintCircle(canvas, gfx::PointF(cx, cy), 3.5f, color_);
        for (int i = 0; i < 8; ++i) {
          const double angle = i * 3.14159265358979323846 / 4.0;
          PaintLine(canvas,
                    gfx::PointF(cx + std::cos(angle) * 6.0f,
                                cy + std::sin(angle) * 6.0f),
                    gfx::PointF(cx + std::cos(angle) * 8.5f,
                                cy + std::sin(angle) * 8.5f),
                    1.7f, color_);
        }
        break;
      case Glyph::kMirror:
        PaintStrokeRect(canvas, gfx::RectF(cx - 9.5f, cy - 7.0f, 12.0f, 9.0f),
                        1.5f, 1.7f, color_);
        PaintStrokeRect(canvas, gfx::RectF(cx - 2.5f, cy - 2.0f, 12.0f, 9.0f),
                        1.5f, 1.7f, color_);
        break;
    }
  }

 private:
  Glyph glyph_;
  SkColor color_;
};

BEGIN_METADATA(GlyphView)
END_METADATA

namespace {

// Returns the friendly name of a screen: its own name when it has one, else
// "Built-in screen" for the screen of a laptop or tablet, else "Screen N".
std::u16string ScreenName(const display::Display& display, size_t index) {
  std::u16string name = base::UTF8ToUTF16(display.label());
  if (name.empty()) {
    name = display.IsInternal()
               ? u"Built-in screen"
               : u"Screen " +
                     base::NumberToString16(static_cast<int>(index + 1));
  }
  return name;
}

// Adds a row with a small glyph on the left and a single-line label. Returns
// the row so the caller can add a switch on the right.
views::BoxLayoutView* AddGlyphRow(views::BoxLayoutView* card,
                                  Glyph glyph,
                                  const std::u16string& text,
                                  SkColor glyph_color) {
  const bool dark = IsDarkMode();
  auto* row = card->AddChildView(std::make_unique<views::BoxLayoutView>());
  row->SetOrientation(views::BoxLayout::Orientation::kHorizontal);
  row->SetCrossAxisAlignment(views::LayoutAlignment::kCenter);
  row->SetBetweenChildSpacing(kRowSpacing);
  row->AddChildView(std::make_unique<GlyphView>(glyph, glyph_color));

  auto* label = row->AddChildView(std::make_unique<views::Label>(text));
  label->SetEnabledColor(TextColor(dark));
  label->SetAutoColorReadabilityEnabled(false);
  row->SetFlexForView(label, 1);
  return row;
}

// Adds a row with a small glyph on the left and a multi-line status label on
// the right. Returns the label so Refresh() can update it.
views::Label* AddGlyphStatusRow(views::BoxLayoutView* card,
                                Glyph glyph,
                                const std::u16string& text,
                                SkColor glyph_color) {
  const bool dark = IsDarkMode();
  auto* row = card->AddChildView(std::make_unique<views::BoxLayoutView>());
  row->SetOrientation(views::BoxLayout::Orientation::kHorizontal);
  row->SetCrossAxisAlignment(views::LayoutAlignment::kStart);
  row->SetBetweenChildSpacing(kRowSpacing);
  row->AddChildView(std::make_unique<GlyphView>(glyph, glyph_color));

  auto* label = row->AddChildView(std::make_unique<views::Label>(text));
  label->SetFontList(gfx::FontList().DeriveWithSizeDelta(-1));
  label->SetEnabledColor(MutedTextColor(dark));
  label->SetAutoColorReadabilityEnabled(false);
  label->SetMultiLine(true);
  label->SetMaxLines(6);
  row->SetFlexForView(label, 1);
  return label;
}

}  // namespace

DisplayPage::DisplayPage() = default;
DisplayPage::~DisplayPage() = default;

std::u16string DisplayPage::Title() const {
  return u"Display";
}

std::u16string DisplayPage::Subtitle() const {
  return u"Screens and night light";
}

std::vector<std::u16string> DisplayPage::Keywords() const {
  return {u"night light", u"monitor", u"screen", u"resolution", u"mirror",
          u"scale", u"size", u"brightness", u"warmer", u"eye"};
}

void DisplayPage::Build(views::View* parent) {
  const bool dark = IsDarkMode();
  const SkColor glyph_color = TextColor(dark);
  auto* column = static_cast<views::BoxLayoutView*>(parent);

  // Screens: which screens are on and how each one is set up.
  auto* screens = AddCard(column, u"Screens");
  screens_card_ = screens;
  if (!screens->children().empty()) {
    screens_title_label_ =
        static_cast<views::Label*>(screens->children().front().get());
  }
  display_status_ =
      AddGlyphStatusRow(screens, Glyph::kScreen, u"Checking screens…",
                        glyph_color);
  if (!screens->children().empty()) {
    views::View* last = screens->children().back().get();
    if (!last->children().empty()) {
      screen_glyph_ = static_cast<GlyphView*>(last->children().front().get());
    }
  }

  // Night Light: the common comfort control.
  auto* night_light = AddCard(column, u"Night Light");
  night_light_card_ = night_light;
  if (!night_light->children().empty()) {
    night_light_title_label_ =
        static_cast<views::Label*>(night_light->children().front().get());
  }
  auto* night_light_row =
      AddGlyphRow(night_light, Glyph::kSun, u"Warmer colors at night",
                  glyph_color);
  if (!night_light_row->children().empty()) {
    sun_glyph_ =
        static_cast<GlyphView*>(night_light_row->children().front().get());
    if (night_light_row->children().size() > 1) {
      night_light_row_label_ =
          static_cast<views::Label*>(night_light_row->children()[1].get());
    }
  }
  night_light_toggle_ = AddToggle(
      night_light_row, u"Night Light",
      base::BindRepeating(&DisplayPage::OnNightLightToggle,
                          weak_factory_.GetWeakPtr()));
  night_light_status_ =
      AddStatusLabel(night_light, u"Checking Night Light…");

  // Advanced: mirroring, only when more than one screen is connected.
  advanced_card_ = AddCard(column, u"Advanced");
  if (!advanced_card_->children().empty()) {
    advanced_title_label_ =
        static_cast<views::Label*>(advanced_card_->children().front().get());
  }
  mirror_row_ =
      AddGlyphRow(advanced_card_, Glyph::kMirror, u"Mirror screens",
                  glyph_color);
  if (!mirror_row_->children().empty()) {
    mirror_glyph_ =
        static_cast<GlyphView*>(mirror_row_->children().front().get());
    if (mirror_row_->children().size() > 1) {
      mirror_row_label_ =
          static_cast<views::Label*>(mirror_row_->children()[1].get());
    }
  }
  mirror_toggle_ = AddToggle(
      mirror_row_, u"Mirror screens",
      base::BindRepeating(&DisplayPage::OnMirrorToggle,
                          weak_factory_.GetWeakPtr()));
  mirror_status_ = AddStatusLabel(advanced_card_, u"");
  advanced_card_->SetVisible(false);
}

void DisplayPage::Refresh() {
  if (!display_status_ || !night_light_toggle_ || !night_light_status_ ||
      !advanced_card_ || !mirror_row_ || !mirror_toggle_ || !mirror_status_) {
    return;
  }
  display::DisplayManager* display_manager =
      ash::Shell::HasInstance() ? ash::Shell::Get()->display_manager()
                                : nullptr;
  if (!display_manager) {
    display_status_->SetText(
        u"Screen information is not available right now. Close and reopen "
        u"Settings to try again.");
    night_light_toggle_->SetEnabled(false);
    night_light_toggle_->SetIsOn(false);
    night_light_status_->SetText(
        u"Night Light cannot be changed right now. Close and reopen Settings "
        u"to try again.");
    advanced_card_->SetVisible(false);
    return;
  }

  const auto& displays = display_manager->active_display_list();
  const display::Display main_display =
      display::Screen::Get() ? display::Screen::Get()->GetPrimaryDisplay()
                             : display::Display();
  std::u16string status;
  for (size_t i = 0; i < displays.size(); ++i) {
    const display::Display& display = displays[i];
    if (!status.empty()) {
      status += u"\n";
    }
    status += ScreenName(display, i);
    if (main_display.is_valid() && main_display.id() == display.id()) {
      status += u" (main screen)";
    }
    const gfx::Size screen_size = display.bounds().size();
    const gfx::Size pixel_size = display.GetSizeInPixel();
    const float scale = display.device_scale_factor();
    status += u" - " + base::NumberToString16(screen_size.width()) +
              u" \u00d7 " + base::NumberToString16(screen_size.height());
    status += u" at " +
              base::NumberToString16(
                  static_cast<int>(std::lround(scale * 100.0f))) +
              u"% size";
    if (pixel_size != screen_size && !pixel_size.IsEmpty()) {
      status += u" (" + base::NumberToString16(pixel_size.width()) +
                u" \u00d7 " + base::NumberToString16(pixel_size.height()) +
                u" pixels)";
    }
  }
  if (status.empty()) {
    status =
        u"No screen was found. Check that the screen is connected, then try "
        u"again.";
  }
  display_status_->SetText(status);

  // Night Light.
  ash::NightLightControllerImpl* night_light =
      ash::Shell::HasInstance() ? ash::Shell::Get()->night_light_controller()
                                : nullptr;
  const bool night_light_available = night_light != nullptr;
  night_light_toggle_->SetEnabled(night_light_available);
  const bool night_light_on =
      night_light_available && night_light->IsNightLightEnabled();
  night_light_toggle_->SetIsOn(night_light_on);
  if (!night_light_available) {
    night_light_status_->SetText(
        u"Night Light is not available on this computer.");
  } else if (night_light_on) {
    night_light_status_->SetText(
        u"On. The screen is warmer now. Turn it off for the usual colors.");
  } else {
    night_light_status_->SetText(
        u"Makes the screen warmer in the evening. Turn it on when the room "
        u"gets dark.");
  }

  // Advanced: mirroring needs a second connected screen.
  const bool can_mirror = display_manager->num_connected_displays() > 1;
  advanced_card_->SetVisible(can_mirror);
  if (can_mirror) {
    mirror_row_->SetVisible(true);
    const bool mirroring = display_manager->IsInMirrorMode();
    mirror_toggle_->SetIsOn(mirroring);
    mirror_status_->SetText(
        mirroring ? u"Both screens show the same picture."
                  : u"Each screen shows its own picture. Turn this on to show "
                    u"the same picture on both screens.");
  }
}

void DisplayPage::ApplyColors() {
  const bool dark = IsDarkMode();
  for (views::BoxLayoutView* card :
       {screens_card_.get(), night_light_card_.get(), advanced_card_.get()}) {
    if (card) {
      card->SetBackground(
          views::CreateRoundedRectBackground(CardColor(dark), kCardRadius));
    }
  }
  for (views::Label* title :
       {screens_title_label_.get(), night_light_title_label_.get(),
        advanced_title_label_.get()}) {
    if (title) {
      title->SetEnabledColor(TextColor(dark));
    }
  }
  for (views::Label* row : {night_light_row_label_.get(), mirror_row_label_.get()}) {
    if (row) {
      row->SetEnabledColor(TextColor(dark));
    }
  }
  for (views::Label* status :
       {display_status_.get(), night_light_status_.get(), mirror_status_.get()}) {
    if (status) {
      status->SetEnabledColor(MutedTextColor(dark));
    }
  }
  for (GlyphView* glyph :
       {screen_glyph_.get(), sun_glyph_.get(), mirror_glyph_.get()}) {
    if (glyph) {
      glyph->SetColor(TextColor(dark));
    }
  }
  if (night_light_toggle_) {
    night_light_toggle_->SetTrackOffColor(ControlOffColor(dark));
  }
  if (mirror_toggle_) {
    mirror_toggle_->SetTrackOffColor(ControlOffColor(dark));
  }
}

void DisplayPage::OnNightLightToggle() {
  ash::NightLightControllerImpl* night_light =
      ash::Shell::HasInstance() ? ash::Shell::Get()->night_light_controller()
                                : nullptr;
  if (!night_light) {
    Refresh();
    return;
  }
  night_light->Toggle();
  Refresh();
}

void DisplayPage::OnMirrorToggle() {
  display::DisplayManager* display_manager =
      ash::Shell::HasInstance() ? ash::Shell::Get()->display_manager()
                                : nullptr;
  if (!display_manager || display_manager->num_connected_displays() <= 1) {
    Refresh();
    return;
  }
  display_manager->SetMirrorMode(
      display_manager->IsInMirrorMode() ? display::MirrorMode::kOff
                                        : display::MirrorMode::kNormal,
      std::nullopt);
  Refresh();
}

}  // namespace kibaos::settings
