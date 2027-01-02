// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ash/system/kibaos/assistant_card.h"

#include <algorithm>
#include <cmath>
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
#include "ui/compositor/compositor.h"
#include "ui/compositor/layer.h"
#include "ui/events/event.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"
#include "ui/gfx/geometry/transform.h"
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
constexpr int kCardHeightDip = 248;
constexpr int kCardBottomMarginDip = 72;
constexpr float kCardCornerRadiusDip = 16;
constexpr int kCardPaddingDip = 16;
constexpr int kCardSpacingDip = 8;
constexpr int kLevelBarHeightDip = 3;

// Solid card fill: the card keeps a translucent widget window only so its
// rounded corners stay clear of the desktop, never for glass.
constexpr SkColor kCardBackgroundColor = SkColorSetRGB(0x1E, 0x1E, 0x1E);
constexpr SkColor kStatusColor = SkColorSetRGB(0xF5, 0xF5, 0xF5);
constexpr SkColor kQuestionColor = SkColorSetRGB(0xB8, 0xC4, 0xD9);

// Motion. This target has no //ash dependency, so the springs here follow the
// shared presets in ash/style/liquid_physics.h by value: kSettleSpring
// (700, 1.0 critical, no bounce) for the card reveal, and kQuickSpring
// (1400, 1.0) for the mascot press with a small bounce (0.8) only after a
// quick tap.
constexpr double kRevealStiffness = 700.0;
constexpr double kRevealDampingRatio = 1.0;
constexpr double kRevealScaleFrom = 0.94;
constexpr double kRevealRiseDip = 6.0;
constexpr double kPressStiffness = 1400.0;
constexpr double kPressDampingRatio = 1.0;
constexpr double kPressFlickDampingRatio = 0.8;
constexpr double kPressScale = 0.92;
constexpr base::TimeDelta kQuickTap = base::Milliseconds(250);
constexpr double kMaxFrameSeconds = 0.033;
constexpr double kSpringSubstepSeconds = 0.004;
constexpr double kSpringRestPosition = 0.005;
constexpr double kSpringRestVelocity = 0.02;

// One semi-implicit Euler step of a mass-1 damped spring. Stiffness and damping
// ratio have the same meaning as in ash::liquid::Spring.
void StepSpring(double* position,
                double* velocity,
                double target,
                double stiffness,
                double damping_ratio,
                double dt) {
  if (!(dt > 0.0)) {
    return;
  }
  const double damping = 2.0 * damping_ratio * std::sqrt(stiffness);
  const double acceleration =
      stiffness * (target - *position) - damping * *velocity;
  *velocity += acceleration * dt;
  *position += *velocity * dt;
}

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
class AssistantCard::Contents : public views::View,
                                public ui::CompositorAnimationObserver {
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
    // The mascot paints to its own layer, so a click can squash it with a
    // layer transform without repainting the whole card.
    mascot_->SetPaintToLayer();
    if (mascot_->layer()) {
      mascot_->layer()->SetFillsBoundsOpaquely(false);
    }

    question_ = AddChildView(std::make_unique<views::Label>());
    question_->SetCanProcessEventsWithinSubtree(false);
    question_->SetHorizontalAlignment(gfx::ALIGN_CENTER);
    question_->SetMultiLine(true);
    question_->SetMaxLines(2);
    question_->SetEnabledColor(kQuestionColor);
    question_->SetVisible(false);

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

  ~Contents() override {
    StopPressObserver();
  }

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

  void SetQuestion(const std::u16string& text) {
    question_->SetText(text);
    question_->SetVisible(!text.empty());
  }

  void SetLevel(double rms) {
    level_->SetValue(rms);
    level_->SetVisible(rms > 0.0);
  }

  // views::View:
  bool OnMousePressed(const ui::MouseEvent& /*event*/) override {
    if (on_click_) {
      on_click_.Run();
    }
    press_started_ = base::TimeTicks::Now();
    pressing_ = true;
    StartPress(/*target=*/1.0, kPressDampingRatio);
    return true;
  }

  void OnMouseReleased(const ui::MouseEvent& /*event*/) override {
    EndPress();
  }

  void OnMouseCaptureLost() override {
    EndPress();
    views::View::OnMouseCaptureLost();
  }

  // ui::CompositorAnimationObserver. Steps the mascot press spring only while
  // it is moving; the observer is removed as soon as it settles.
  void OnAnimationStep(base::TimeTicks timestamp) override {
    if (!mascot_ || !mascot_->layer()) {
      StopPressObserver();
      return;
    }
    if (last_frame_.is_null()) {
      last_frame_ = timestamp;
    }
    const double dt = std::clamp(
        (timestamp - last_frame_).InSecondsF(), 0.0, kMaxFrameSeconds);
    last_frame_ = timestamp;
    StepSpringValue(dt, &press_position_, &press_velocity_, press_target_,
                    kPressStiffness, press_damping_ratio_);
    ApplyPress();
    if (std::abs(press_target_ - press_position_) < kSpringRestPosition &&
        std::abs(press_velocity_) < kSpringRestVelocity) {
      press_position_ = press_target_;
      press_velocity_ = 0.0;
      ApplyPress();
      StopPressObserver();
    }
  }

  void OnCompositingShuttingDown(ui::Compositor* compositor) override {
    observing_ = false;
    compositor_ = nullptr;
    last_frame_ = base::TimeTicks();
  }

 private:
  // Releases the press: a quick tap settles with a small bounce, a long press
  // comes back critically damped.
  void EndPress() {
    if (!pressing_) {
      return;
    }
    pressing_ = false;
    const base::TimeDelta held = base::TimeTicks::Now() - press_started_;
    StartPress(/*target=*/0.0,
               held < kQuickTap ? kPressFlickDampingRatio : kPressDampingRatio);
  }

  void StartPress(double target, double damping_ratio) {
    press_target_ = target;
    press_damping_ratio_ = damping_ratio;
    if (!mascot_ || !mascot_->layer() ||
        gfx::Animation::PrefersReducedMotion()) {
      press_position_ = target;
      press_velocity_ = 0.0;
      StopPressObserver();
      ApplyPress();
      return;
    }
    StartPressObserver();
    ApplyPress();
  }

  void StartPressObserver() {
    if (observing_) {
      return;
    }
    views::Widget* widget = GetWidget();
    ui::Compositor* compositor = widget ? widget->GetCompositor() : nullptr;
    if (!compositor) {
      press_position_ = press_target_;
      press_velocity_ = 0.0;
      ApplyPress();
      return;
    }
    compositor_ = compositor;
    compositor_->AddAnimationObserver(this);
    observing_ = true;
    last_frame_ = base::TimeTicks();
  }

  void StopPressObserver() {
    if (!observing_) {
      return;
    }
    observing_ = false;
    last_frame_ = base::TimeTicks();
    if (compositor_) {
      compositor_->RemoveAnimationObserver(this);
      compositor_ = nullptr;
    }
  }

  void ApplyPress() {
    if (!mascot_ || !mascot_->layer()) {
      return;
    }
    const double press = std::clamp(press_position_, 0.0, 1.0);
    const double scale = 1.0 - (1.0 - kPressScale) * press;
    const gfx::Size bounds = mascot_->GetLocalBounds().size();
    gfx::Transform transform;
    transform.Translate(
        static_cast<float>(bounds.width() * (1.0 - scale) / 2.0),
        static_cast<float>(bounds.height() * (1.0 - scale) / 2.0));
    transform.Scale(static_cast<float>(scale), static_cast<float>(scale));
    mascot_->layer()->SetTransform(transform);
  }

  // Steps a spring by |dt| in short substeps, like the shared liquid springs.
  static void StepSpringValue(double dt,
                              double* position,
                              double* velocity,
                              double target,
                              double stiffness,
                              double damping_ratio) {
    if (!(dt > 0.0)) {
      return;
    }
    const int steps = std::max(
        1, static_cast<int>(std::ceil(dt / kSpringSubstepSeconds)));
    const double h = dt / steps;
    for (int i = 0; i < steps; ++i) {
      StepSpring(position, velocity, target, stiffness, damping_ratio, h);
    }
  }

  raw_ptr<views::ImageView> mascot_ = nullptr;
  raw_ptr<views::Label> question_ = nullptr;
  raw_ptr<views::Label> status_ = nullptr;
  raw_ptr<views::ProgressBar> level_ = nullptr;
  base::RepeatingClosure on_click_;

  // Mascot press squash, 0 (rest) to 1 (fully pressed).
  bool pressing_ = false;
  base::TimeTicks press_started_;
  double press_position_ = 0.0;
  double press_velocity_ = 0.0;
  double press_target_ = 0.0;
  double press_damping_ratio_ = kPressDampingRatio;
  raw_ptr<ui::Compositor> compositor_ = nullptr;
  bool observing_ = false;
  base::TimeTicks last_frame_;
};

AssistantCard::AssistantCard() {
  // The card is a glance, never a place to type: it must not take activation
  // away from whatever the person is working in.
  SetCanActivate(false);
}

AssistantCard::~AssistantCard() {
  StopRevealObserver();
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
  // Solid card: no backdrop blur. A blurred or translucent layer blackens the
  // whole LDE shell frame on the software GL path.
  if (ui::Layer* layer = widget_->GetLayer()) {
    layer->SetBackgroundBlur(0.0f);
  }
  widget_->SetZOrderLevel(ui::ZOrderLevel::kFloatingWindow);
  widget_->SetVisibilityChangedAnimationsEnabled(true);
}

void AssistantCard::Show(const std::string& state, const std::string& status) {
  if (!widget_ || !parent_) {
    return;
  }
  SetState(state, status);
  PlaceAboveBottomCentre();
  const bool was_visible = widget_->IsVisible();
  hiding_ = false;
  widget_->ShowInactive();

  if (gfx::Animation::PrefersReducedMotion()) {
    // Reduced motion: the card is in place at once, no rise or fade.
    StopRevealObserver();
    reveal_position_ = 1.0;
    reveal_velocity_ = 0.0;
    reveal_target_ = 1.0;
    if (ui::Layer* layer = widget_->GetLayer()) {
      layer->SetOpacity(1.0f);
      layer->SetTransform(gfx::Transform());
    }
    return;
  }

  // A show while the card is still fading out continues from where it is and
  // keeps its velocity; a show from fully hidden starts the rise from zero.
  if (!was_visible && !observing_compositor_) {
    reveal_position_ = 0.0;
    reveal_velocity_ = 0.0;
  }
  StartReveal(1.0);
}

void AssistantCard::Hide() {
  if (!widget_ || !widget_->IsVisible()) {
    return;
  }

  if (gfx::Animation::PrefersReducedMotion() || !widget_->GetCompositor()) {
    StopRevealObserver();
    hiding_ = false;
    reveal_position_ = 0.0;
    reveal_velocity_ = 0.0;
    reveal_target_ = 0.0;
    widget_->Hide();
    if (ui::Layer* layer = widget_->GetLayer()) {
      layer->SetOpacity(1.0f);
      layer->SetTransform(gfx::Transform());
    }
    return;
  }

  // Fade out and drop a few DIP, then hide the widget when the spring settles.
  hiding_ = true;
  StartReveal(0.0);
}

void AssistantCard::StartReveal(double target) {
  reveal_target_ = target;
  if (!widget_) {
    return;
  }
  if (!widget_->GetCompositor()) {
    reveal_position_ = target;
    reveal_velocity_ = 0.0;
    ApplyReveal();
    FinishHideIfNeeded();
    return;
  }
  StartRevealObserver();
  ApplyReveal();
}

void AssistantCard::StartRevealObserver() {
  if (observing_compositor_ || !widget_) {
    return;
  }
  ui::Compositor* compositor = widget_->GetCompositor();
  if (!compositor) {
    return;
  }
  compositor_ = compositor;
  compositor_->AddAnimationObserver(this);
  observing_compositor_ = true;
  last_frame_ = base::TimeTicks();
}

void AssistantCard::StopRevealObserver() {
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

void AssistantCard::ApplyReveal() {
  if (!widget_) {
    return;
  }
  ui::Layer* layer = widget_->GetLayer();
  if (!layer) {
    return;
  }
  const double reveal = std::clamp(reveal_position_, 0.0, 1.0);
  layer->SetOpacity(static_cast<float>(reveal));

  // Scale about the centre from 0.94 and rise 6 DIP from below, so the card
  // comes up off the desktop like a drop settling.
  const double scale = kRevealScaleFrom + (1.0 - kRevealScaleFrom) * reveal;
  const double rise = (1.0 - reveal) * kRevealRiseDip;
  gfx::Rect bounds = layer->bounds();
  if (bounds.IsEmpty()) {
    bounds.set_size(widget_->GetWindowBoundsInScreen().size());
  }
  gfx::Transform transform;
  transform.Translate(
      static_cast<float>(bounds.width() * (1.0 - scale) / 2.0),
      static_cast<float>(bounds.height() * (1.0 - scale) / 2.0 + rise));
  transform.Scale(static_cast<float>(scale), static_cast<float>(scale));
  layer->SetTransform(transform);
}

void AssistantCard::FinishHideIfNeeded() {
  if (!hiding_ || !widget_) {
    return;
  }
  if (std::abs(reveal_position_) > kSpringRestPosition) {
    return;
  }
  hiding_ = false;
  StopRevealObserver();
  reveal_position_ = 0.0;
  reveal_velocity_ = 0.0;
  reveal_target_ = 0.0;
  widget_->Hide();
  // The hidden widget goes back to rest, so the next show starts clean.
  if (ui::Layer* layer = widget_->GetLayer()) {
    layer->SetOpacity(1.0f);
    layer->SetTransform(gfx::Transform());
  }
}

void AssistantCard::OnAnimationStep(base::TimeTicks timestamp) {
  if (!widget_ || !widget_->IsVisible()) {
    StopRevealObserver();
    return;
  }
  if (last_frame_.is_null()) {
    last_frame_ = timestamp;
  }
  const double dt = std::clamp(
      (timestamp - last_frame_).InSecondsF(), 0.0, kMaxFrameSeconds);
  last_frame_ = timestamp;

  if (dt > 0.0) {
    const int steps = std::max(
        1, static_cast<int>(std::ceil(dt / kSpringSubstepSeconds)));
    const double h = dt / steps;
    for (int i = 0; i < steps; ++i) {
      StepSpring(&reveal_position_, &reveal_velocity_, reveal_target_,
                 kRevealStiffness, kRevealDampingRatio, h);
    }
  }
  // The fade itself never leaves [0, 1], even if a hard interruption gives
  // the spring some extra speed.
  reveal_position_ = std::clamp(reveal_position_, -0.02, 1.02);
  ApplyReveal();

  if (std::abs(reveal_target_ - reveal_position_) < kSpringRestPosition &&
      std::abs(reveal_velocity_) < kSpringRestVelocity) {
    reveal_position_ = reveal_target_;
    reveal_velocity_ = 0.0;
    StopRevealObserver();
    if (hiding_) {
      FinishHideIfNeeded();
    } else {
      if (ui::Layer* layer = widget_->GetLayer()) {
        layer->SetOpacity(1.0f);
        layer->SetTransform(gfx::Transform());
      }
    }
  }
}

void AssistantCard::OnCompositingShuttingDown(ui::Compositor* compositor) {
  // The compositor removes its observers itself; do not call back into it.
  observing_compositor_ = false;
  compositor_ = nullptr;
  last_frame_ = base::TimeTicks();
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

void AssistantCard::SetQuestion(const std::string& question) {
  if (contents_) {
    contents_->SetQuestion(base::UTF8ToUTF16(question));
  }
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
