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
#include "ui/gfx/native_widget_types.h"
#include "ui/views/widget/widget_delegate.h"

namespace aura {
class Window;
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
// window the person is working in.
//
// The card draws KibaOS' shipped art from /usr/share/kibaos/gummi.png at
// runtime and degrades to a card without the mascot when that art is missing or
// does not decode.
class AssistantCard : public views::WidgetDelegate {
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
  // Shows what was heard or answered in place of the state text.
  void SetCaption(const std::string& caption);
  // |rms| is the daemon's Level signal, 0..1.
  void SetLevel(double rms);

  // views::WidgetDelegate:
  views::View* GetContentsView() override;

 private:
  class Contents;

  void OnMascotClicked();
  void PlaceAboveBottomCentre();

  std::unique_ptr<views::Widget> widget_;
  raw_ptr<Contents> contents_ = nullptr;
  raw_ptr<aura::Window> parent_ = nullptr;
  ActionCallback on_mascot_clicked_;
  base::WeakPtrFactory<AssistantCard> weak_factory_{this};
};

}  // namespace kibaos
}  // namespace ash

#endif  // ASH_SYSTEM_KIBAOS_ASSISTANT_CARD_H_
