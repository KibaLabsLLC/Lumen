// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef ASH_SYSTEM_KIBAOS_ASSISTANT_CARD_H_
#define ASH_SYSTEM_KIBAOS_ASSISTANT_CARD_H_

#include <memory>
#include <string>

#include "base/functional/callback.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/time/time.h"
#include "ui/compositor/compositor_animation_observer.h"
#include "ui/gfx/native_ui_types.h"
#include "ui/views/widget/widget_delegate.h"

namespace aura {
class Window;
}

namespace ui {
class Compositor;
}

namespace views {
class View;
class Widget;
}  // namespace views

namespace ash {
namespace kibaos {

// The Gummi assistant card: the mascot, what the assistant is doing, and a
// level bar while it listens. It is a frameless floating window that never
// takes activation, so talking to the assistant does not steal focus from the
// window the person is working in. It opens and closes on a critically damped
// spring (a small rise and fade; no bounce), and the mascot gives a quick
// squash-and-settle on a click. All motion stops when the card is at rest and
// is skipped when the user prefers reduced motion.
//
// The card draws KibaOS' shipped art from /usr/share/kibaos/gummi.png at
// runtime and degrades to a card without the mascot when that art is missing or
// does not decode.
class AssistantCard : public views::WidgetDelegate,
                      public ui::CompositorAnimationObserver {
 public:
  using ActionCallback = base::RepeatingClosure;

  AssistantCard();
  ~AssistantCard() override;

  AssistantCard(const AssistantCard&) = delete;
  AssistantCard& operator=(const AssistantCard&) = delete;

  // Creates the hidden card window under |parent|. |on_mascot_clicked| fires
  // when the mascot is clicked.
  void Init(gfx::NativeView parent, ActionCallback on_mascot_clicked);

  // Opens the card without activation and shows what the assistant is doing.
  void Show(const std::string& state, const std::string& status);
  void Hide();
  bool IsVisible() const;

  void SetState(const std::string& state, const std::string& status);
  // Shows the question the person asked above the state text. Empty hides it.
  void SetQuestion(const std::string& question);
  // Shows what was heard or answered in place of the state text.
  void SetCaption(const std::string& caption);
  // |rms| is the daemon's Level signal, 0..1.
  void SetLevel(double rms);

  // views::WidgetDelegate:
  views::View* GetContentsView() override;

  // ui::CompositorAnimationObserver. Steps the show/hide spring on the card's
  // layer only while the card is opening or closing.
  void OnAnimationStep(base::TimeTicks timestamp) override;
  void OnCompositingShuttingDown(ui::Compositor* compositor) override;

 private:
  class Contents;

  void OnMascotClicked();
  void PlaceAboveBottomCentre();
  // Starts the show (target 1) or hide (target 0) of the reveal spring and
  // makes sure the frame observer runs until it settles.
  void StartReveal(double target);
  void StartRevealObserver();
  void StopRevealObserver();
  // Applies the reveal spring to the card layer: a small rise and a fade.
  void ApplyReveal();
  // Finishes a pending hide once the reveal spring has settled at 0.
  void FinishHideIfNeeded();

  std::unique_ptr<views::Widget> widget_;
  raw_ptr<Contents> contents_ = nullptr;
  raw_ptr<aura::Window> parent_ = nullptr;
  ActionCallback on_mascot_clicked_;

  raw_ptr<ui::Compositor> compositor_ = nullptr;
  bool observing_compositor_ = false;
  bool hiding_ = false;
  base::TimeTicks last_frame_;
  // Reveal spring, 0 (hidden) to 1 (shown). Interruptible: a show during a
  // hide continues from the current position and keeps its velocity.
  double reveal_position_ = 0.0;
  double reveal_velocity_ = 0.0;
  double reveal_target_ = 0.0;

  base::WeakPtrFactory<AssistantCard> weak_factory_{this};
};

}  // namespace kibaos
}  // namespace ash

#endif  // ASH_SYSTEM_KIBAOS_ASSISTANT_CARD_H_
