// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/system/kibaos/assistant_card.h"

#include <memory>
#include <string>
#include <utility>

#include "base/containers/span.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/strings/utf_string_conversions.h"
#include "skia/ext/image_operations.h"
#include "ui/aura/window.h"
#include "ui/base/models/image_model.h"
#include "ui/base/ui_base_types.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/image/image.h"
#include "ui/gfx/image/image_skia.h"
#include "ui/gfx/image/image_skia_operations.h"
#include "ui/views/background.h"
#include "ui/views/controls/image_view.h"
#include "ui/views/controls/label.h"
#include "ui/views/controls/progress_bar.h"
#include "ui/views/layout/box_layout.h"
#include "ui/views/view.h"
#include "ui/views/widget/widget.h"

namespace ash {
namespace kibaos {

namespace {

// The mascot kibaos-kai installs. The shell reads its own art out of the same
// directory (default-wallpaper.png, Xresources, gtk-4.0/), so replacing this
// file changes the mascot: the card never embeds a copy of the PNG.
constexpr char kMascotPath[] = "/usr/share/kibaos/gummi.png";

constexpr int kMascotDip = 96;
constexpr int kCardWidthDip = 320;
constexpr int kCardHeightDip = 224;
constexpr int kCardBottomMarginDip = 72;
constexpr float kCardCornerRadiusDip = 16;
constexpr int kCardPaddingDip = 16;
constexpr int kCardSpacingDip = 8;
constexpr int kLevelBarHeightDip = 3;

constexpr SkColor kCardBackgroundColor = SkColorSetARGB(0xF2, 0x1E, 0x1E, 0x1E);
constexpr SkColor kStatusColor = SkColorSetRGB(0xF5, 0xF5, 0xF5);

// Reads and rescales the mascot. Returns an empty image when the art is missing
// or does not decode, which the card draws without rather than failing on.
gfx::ImageSkia LoadMascot() {
  std::string bytes;
  if (!base::ReadFileToString(base::FilePath(kMascotPath), &bytes) ||
      bytes.empty()) {
    LOG(WARNING) << "No assistant art at " << kMascotPath
                 << "; drawing the card without the mascot.";
    return gfx::ImageSkia();
  }

  const gfx::Image image =
      gfx::Image::CreateFrom1xPNGBytes(base::as_byte_span(bytes));
  if (image.IsEmpty()) {
    LOG(WARNING) << "The assistant art at " << kMascotPath
                 << " does not decode; drawing the card without the mascot.";
    return gfx::ImageSkia();
  }

  return gfx::ImageSkiaOperations::CreateResizedImage(
      image.AsImageSkia(), skia::ImageOperations::RESIZE_BEST,
      gfx::Size(kMascotDip, kMascotDip));
}

// What the state strings from org.kibaos.Kiba1 read like on the card. Every
// line is plain words for a person who does not know what a model or a
// microphone daemon is, and every problem says what to do next.
std::u16string StateText(const std::string& state) {
  if (state == "setup") {
    return u"Getting your voice helper ready. This takes a moment.";
  }
  if (state == "unavailable") {
    return u"Your voice helper is not running. Try again in a moment.";
  }
  if (state == "listening") {
    return u"Listening. Speak now.";
  }
  if (state == "transcribing") {
    return u"Writing down what you said";
  }
  if (state == "thinking") {
    return u"Thinking";
  }
  if (state == "speaking") {
    return u"Speaking. Tap me to stop.";
  }
  return u"Tap me to talk";
}

// The helper's own Status text can use words like "loading model" that mean
// nothing to a person. Replace the phrases we know with plain words that say
// what is happening and what to do next; keep any other text as it is.
std::u16string PlainStatus(const std::string& status) {
  std::string lower = status;
  for (char& c : lower) {
    if (c >= 'A' && c <= 'Z') {
      c = static_cast<char>(c - 'A' + 'a');
    }
  }
  if (lower == "loading model") {
    return u"Getting ready. This takes a moment.";
  }
  if (lower == "no microphone") {
    return u"No microphone was found. Connect one, then tap me to talk.";
  }
  if (lower == "downloading model" || lower == "downloading") {
    return u"Finishing setup. This takes a moment.";
  }
  if (lower == "no network" || lower == "offline") {
    return u"You are offline. Connect to the internet, then try again.";
  }
  return base::UTF8ToUTF16(status);
}

}  // namespace

// The inside of the card: mascot, one line of text and the level bar.
class AssistantCard::Contents : public views::View {
 public:
  Contents() {
    // A plain name for assistive readers, so the card is not an unlabeled
    // window when it opens without focus.
    SetAccessibleName(u"Voice helper");
    SetLayoutManager(std::make_unique<views::BoxLayout>(
        views::BoxLayout::Orientation::kVertical, gfx::Insets(kCardPaddingDip),
        kCardSpacingDip));
    SetBackground(views::CreateRoundedRectBackground(kCardBackgroundColor,
                                                     kCardCornerRadiusDip));
    SetPreferredSize(gfx::Size(kCardWidthDip, kCardHeightDip));

    mascot_ = AddChildView(std::make_unique<views::ImageView>());
    mascot_->SetCanProcessEventsWithinSubtree(false);
    mascot_->SetVisible(false);

    status_ = AddChildView(std::make_unique<views::Label>());
    status_->SetCanProcessEventsWithinSubtree(false);
    status_->SetHorizontalAlignment(gfx::ALIGN_CENTER);
    status_->SetMultiLine(true);
    status_->SetEnabledColor(kStatusColor);

    level_ = AddChildView(std::make_unique<views::ProgressBar>());
    level_->SetCanProcessEventsWithinSubtree(false);
    level_->SetPreferredSize(
        gfx::Size(kCardWidthDip - 2 * kCardPaddingDip, kLevelBarHeightDip));
    level_->SetValue(0.0);
    level_->SetVisible(false);
  }

  ~Contents() override = default;

  void set_on_click(base::RepeatingClosure on_click) {
    on_click_ = std::move(on_click);
  }

  void SetMascot(const gfx::ImageSkia& mascot) {
    if (mascot.isNull()) {
      mascot_->SetVisible(false);
      return;
    }
    mascot_->SetImage(ui::ImageModel::FromImageSkia(mascot));
    mascot_->SetVisible(true);
  }

  void SetStatus(const std::u16string& text) {
    status_->SetText(text);
    status_->SetVisible(!text.empty());
  }

  void SetLevel(double rms) {
    level_->SetValue(rms);
    level_->SetVisible(rms > 0.0);
  }

  // views::View:
  bool OnMousePressed(const ui::MouseEvent&) override {
    if (on_click_) {
      on_click_.Run();
    }
    return true;
  }

 private:
  raw_ptr<views::ImageView> mascot_ = nullptr;
  raw_ptr<views::Label> status_ = nullptr;
  raw_ptr<views::ProgressBar> level_ = nullptr;
  base::RepeatingClosure on_click_;
};

AssistantCard::AssistantCard() {
  // The card is a glance, never a place to type: it must not take activation
  // away from whatever the person is working in.
  SetCanActivate(false);
}

AssistantCard::~AssistantCard() {
  if (widget_) {
    widget_->CloseNow();
  }
}

void AssistantCard::Init(gfx::NativeView parent,
                         ActionCallback on_mascot_clicked) {
  parent_ = parent;
  on_mascot_clicked_ = std::move(on_mascot_clicked);

  // Owned by the widget once it is initialised.
  contents_ = new Contents();
  contents_->set_on_click(base::BindRepeating(&AssistantCard::OnMascotClicked,
                                              weak_factory_.GetWeakPtr()));
  contents_->SetMascot(LoadMascot());

  // The card owns its widget, so it uses CLIENT_OWNS_WIDGET.
  views::Widget::InitParams params(
      views::Widget::InitParams::CLIENT_OWNS_WIDGET,
      views::Widget::InitParams::TYPE_WINDOW_FRAMELESS);
  params.delegate = this;
  params.parent = parent;
  params.name = "KibaAssistantCard";
  // Transparent outside the rounded card and no shadow: the card floats over
  // the desktop rather than looking like a window.
  params.opacity = views::Widget::InitParams::WindowOpacity::kTranslucent;
  params.shadow_type = views::Widget::InitParams::ShadowType::kNone;

  widget_ = std::make_unique<views::Widget>();
  widget_->Init(std::move(params));
  widget_->SetZOrderLevel(ui::ZOrderLevel::kFloatingWindow);
  widget_->SetVisibilityChangedAnimationsEnabled(true);
}

void AssistantCard::Show(const std::string& state, const std::string& status) {
  if (!widget_ || !parent_) {
    return;
  }
  SetState(state, status);
  PlaceAboveBottomCentre();
  widget_->ShowInactive();
}

void AssistantCard::Hide() {
  if (widget_) {
    widget_->Hide();
  }
}

bool AssistantCard::IsVisible() const {
  return widget_ && widget_->IsVisible();
}

void AssistantCard::SetState(const std::string& state,
                             const std::string& status) {
  if (!contents_) {
    return;
  }
  // The daemon's Status is the assistant's own words ("loading model", "no
  // microphone"); it is shown in plain words when we know the phrase. Fall
  // back to a description of the state when it has no text.
  contents_->SetStatus(status.empty() ? StateText(state) : PlainStatus(status));
}

void AssistantCard::SetCaption(const std::string& caption) {
  if (!contents_) {
    return;
  }
  contents_->SetStatus(base::UTF8ToUTF16(caption));
}

void AssistantCard::SetLevel(double rms) {
  if (contents_) {
    contents_->SetLevel(rms < 0.0 ? 0.0 : (rms > 1.0 ? 1.0 : rms));
  }
}

views::View* AssistantCard::GetContentsView() {
  return contents_;
}

void AssistantCard::OnMascotClicked() {
  if (on_mascot_clicked_) {
    on_mascot_clicked_.Run();
  }
}

void AssistantCard::PlaceAboveBottomCentre() {
  const gfx::Rect area = parent_->GetBoundsInScreen();
  const gfx::Size size(kCardWidthDip, kCardHeightDip);
  const gfx::Point origin(area.CenterPoint().x() - size.width() / 2,
                          area.bottom() - size.height() - kCardBottomMarginDip);
  widget_->SetBounds(gfx::Rect(origin, size));
}

}  // namespace kibaos
}  // namespace ash
