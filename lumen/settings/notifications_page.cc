// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/settings/notifications_page.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

#include "ash/system/kibaos/kiba_icon_theme.h"
#include "ash/style/kibaos_theme.h"
#include "base/functional/bind.h"
#include "cc/paint/paint_flags.h"
#include "ash/style/switch.h"
#include "lumen/settings/settings_common.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/gfx/canvas.h"
#include "ui/gfx/font_list.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/gfx/geometry/point_f.h"
#include "ui/gfx/geometry/rect_f.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/message_center/message_center.h"
#include "ui/views/background.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/layout/box_layout_view.h"
#include "ui/views/view.h"

namespace kibaos::settings {

namespace {

// Bundled pack icons are 64 px; reject anything empty or out of range so the
// painted fallback glyph is used instead.
constexpr int kMaxIconPixels = 512;
constexpr int kGlyphSize = 44;
constexpr int kIconPixels = 22;

bool IsUsableIcon(const gfx::ImageSkia& icon) {
  return !icon.isNull() && icon.width() >= 16 && icon.height() >= 16 &&
         icon.width() <= kMaxIconPixels && icon.height() <= kMaxIconPixels;
}

}  // namespace

// A rounded tile with the Do Not Disturb symbol: a ring with a bar through
// it. When Do Not Disturb is on the tile is blue with a white symbol; when
// off it is the soft grey tile with the icon pack glyph, or the dark symbol
// when the pack has no icon.
class DndGlyphView : public views::View {
  METADATA_HEADER(DndGlyphView, views::View)

 public:
  DndGlyphView() { SetPreferredSize(gfx::Size(kGlyphSize, kGlyphSize)); }

  void SetIcon(const gfx::ImageSkia& icon) { icon_ = icon; }
  void SetActive(bool active) {
    if (active_ != active) {
      active_ = active;
      SchedulePaint();
    }
  }

  void OnPaint(gfx::Canvas* canvas) override {
    const gfx::RectF tile(0.0f, 0.0f, kGlyphSize, kGlyphSize);
    const bool dark = IsDarkMode();
    const SkColor tile_color =
        active_ ? kAccentColor
                : (dark ? CardColor(true) : ash::kibaos::kMockupTile);
    cc::PaintFlags tile_flags;
    tile_flags.setAntiAlias(true);
    tile_flags.setColor(tile_color);
    canvas->DrawRoundRect(tile, 12.0f, tile_flags);

    // The dark pack symbol has too little contrast on the dark tile, so the
    // painted light symbol is used in dark mode.
    const gfx::PointF center(kGlyphSize / 2.0f, kGlyphSize / 2.0f);
    if (!active_ && !dark && IsUsableIcon(icon_)) {
      canvas->DrawImageInt(icon_, 0, 0, icon_.width(), icon_.height(),
                           static_cast<int>(center.x() - kIconPixels / 2.0f),
                           static_cast<int>(center.y() - kIconPixels / 2.0f),
                           kIconPixels, kIconPixels, /*filter=*/true);
      return;
    }

    const SkColor glyph_color =
        active_ ? SK_ColorWHITE : TextColor(dark);
    cc::PaintFlags ring;
    ring.setAntiAlias(true);
    ring.setStyle(cc::PaintFlags::kStroke_Style);
    ring.setStrokeWidth(2.0f);
    ring.setColor(glyph_color);
    canvas->DrawCircle(center, 8.0f, ring);

    cc::PaintFlags bar;
    bar.setAntiAlias(true);
    bar.setStrokeWidth(2.0f);
    bar.setStrokeCap(cc::PaintFlags::Cap::kRound_Cap);
    bar.setColor(glyph_color);
    canvas->DrawLine(gfx::PointF(center.x() - 4.0f, center.y()),
                     gfx::PointF(center.x() + 4.0f, center.y()), bar);
  }

 private:
  gfx::ImageSkia icon_;
  bool active_ = false;
};

BEGIN_METADATA(DndGlyphView)
END_METADATA

NotificationsPage::NotificationsPage() = default;
NotificationsPage::~NotificationsPage() = default;

std::u16string NotificationsPage::Title() const {
  return u"Notifications";
}

std::vector<std::u16string> NotificationsPage::Keywords() const {
  return {u"do not disturb", u"quiet", u"silence", u"alerts", u"banners",
          u"pop-ups"};
}

void NotificationsPage::Build(views::View* parent) {
  const bool dark = IsDarkMode();
  auto* column = static_cast<views::BoxLayoutView*>(parent);
  auto* notifications = AddCard(column, u"Notifications");
  card_ = notifications;
  if (!notifications->children().empty()) {
    title_label_ =
        static_cast<views::Label*>(notifications->children().front().get());
  }

  // Preload the pack glyph once, here, and never inside OnPaint.
  dnd_icon_ = ash::kibaos::GetKibaThemedIcon("notifications-disabled-symbolic");
  if (!IsUsableIcon(dnd_icon_)) {
    dnd_icon_ = gfx::ImageSkia();
  }

  auto* row = notifications->AddChildView(std::make_unique<views::BoxLayoutView>());
  row->SetOrientation(views::BoxLayout::Orientation::kHorizontal);
  row->SetCrossAxisAlignment(views::LayoutAlignment::kCenter);
  row->SetBetweenChildSpacing(kRowSpacing);

  auto* glyph = row->AddChildView(std::make_unique<DndGlyphView>());
  glyph->SetIcon(dnd_icon_);
  glyph_ref_ = glyph;

  auto* text_column =
      row->AddChildView(std::make_unique<views::BoxLayoutView>());
  row->SetFlexForView(text_column, 1);
  text_column->SetOrientation(views::BoxLayout::Orientation::kVertical);
  text_column->SetBetweenChildSpacing(2);
  text_column->SetCrossAxisAlignment(views::LayoutAlignment::kStart);

  auto* title =
      text_column->AddChildView(std::make_unique<views::Label>(u"Do Not Disturb"));
  title->SetFontList(gfx::FontList().DeriveWithSizeDelta(1));
  title->SetEnabledColor(TextColor(dark));
  title->SetAutoColorReadabilityEnabled(false);
  row_title_label_ = title;

  auto* subtitle = text_column->AddChildView(
      std::make_unique<views::Label>(u"Silence banners and sounds."));
  subtitle->SetFontList(gfx::FontList().DeriveWithSizeDelta(-1));
  subtitle->SetEnabledColor(MutedTextColor(dark));
  subtitle->SetAutoColorReadabilityEnabled(false);
  row_subtitle_label_ = subtitle;

  dnd_toggle_ = AddToggle(
      row, u"Do Not Disturb",
      base::BindRepeating(&NotificationsPage::OnDndToggle,
                          weak_factory_.GetWeakPtr()));

  status_label_ = AddStatusLabel(notifications, u"Checking notification state…");
}

void NotificationsPage::Refresh() {
  if (!dnd_toggle_) {
    return;
  }
  message_center::MessageCenter* message_center =
      message_center::MessageCenter::Get();
  const bool available = message_center != nullptr;
  const bool silent = available && message_center->IsQuietMode();

  dnd_toggle_->SetEnabled(available);
  dnd_toggle_->SetIsOn(silent);
  if (glyph_ref_) {
    glyph_ref_->SetActive(silent);
  }
  if (!status_label_) {
    return;
  }
  if (!available) {
    status_label_->SetText(
        u"Notifications cannot be changed right now. Close Settings and open "
        u"it again.");
  } else if (silent) {
    status_label_->SetText(
        u"On. Banners and sounds are silenced until you turn this off.");
  } else {
    status_label_->SetText(
        u"Off. Banners and sounds are shown as usual.");
  }
}

void NotificationsPage::ApplyColors() {
  const bool dark = IsDarkMode();
  if (card_) {
    card_->SetBackground(
        views::CreateRoundedRectBackground(CardColor(dark), kCardRadius));
  }
  if (title_label_) {
    title_label_->SetEnabledColor(TextColor(dark));
  }
  if (row_title_label_) {
    row_title_label_->SetEnabledColor(TextColor(dark));
  }
  if (row_subtitle_label_) {
    row_subtitle_label_->SetEnabledColor(MutedTextColor(dark));
  }
  if (status_label_) {
    status_label_->SetEnabledColor(MutedTextColor(dark));
  }
  if (dnd_toggle_) {
    dnd_toggle_->SetTrackOffColor(ControlOffColor(dark));
  }
  if (glyph_ref_) {
    glyph_ref_->SchedulePaint();
  }
}

void NotificationsPage::OnDndToggle() {
  message_center::MessageCenter* message_center =
      message_center::MessageCenter::Get();
  if (!message_center) {
    Refresh();
    return;
  }
  message_center->SetQuietMode(!message_center->IsQuietMode());
  Refresh();
}

}  // namespace kibaos::settings
