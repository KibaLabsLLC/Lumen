// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/lumen_keyboard_ui_factory.h"

#include <memory>
#include <utility>

#include "ash/keyboard/ui/keyboard_ui.h"
#include "base/check_op.h"
#include "base/task/sequenced_task_runner.h"
#include "ui/aura/window.h"
#include "ui/compositor/layer_type.h"
#include "ui/display/display.h"
#include "ui/display/screen.h"
#include "ui/gfx/geometry/rect.h"

namespace kibaos {

namespace {

// The window into which Ash draws the virtual keyboard.
//
// The keys themselves come from the input method, so the window carries no
// contents of its own: Ash only needs a real Aura window, at the bottom of the
// primary display, and the load callback that tells it the window is ready.
class LumenKeyboardUI : public keyboard::KeyboardUI {
 public:
  explicit LumenKeyboardUI(ui::InputMethod* input_method)
      : input_method_(input_method) {}

  LumenKeyboardUI(const LumenKeyboardUI&) = delete;
  LumenKeyboardUI& operator=(const LumenKeyboardUI&) = delete;

  ~LumenKeyboardUI() override {
    // The window goes before the input method it points at.
    window_.reset();
  }

  // keyboard::KeyboardUI implementation.
  aura::Window* LoadKeyboardWindow(LoadCallback callback) override {
    CHECK(!window_) << "LoadKeyboardWindow() called more than once";

    window_ = std::make_unique<aura::Window>(/*delegate=*/nullptr);
    window_->Init(ui::LAYER_NOT_DRAWN);
    window_->SetName("On-screen keyboard");
    window_->set_owned_by_parent(false);

    // The bottom third of the primary display, which is the share Ash gives an
    // on-screen keyboard on a desktop screen.
    display::Screen* screen = display::Screen::Get();
    if (screen) {
      const gfx::Rect root_bounds = screen->GetPrimaryDisplay().bounds();
      const int keyboard_height = root_bounds.height() / 3;
      window_->SetBounds(
          gfx::Rect(root_bounds.x(), root_bounds.bottom() - keyboard_height,
                    root_bounds.width(), keyboard_height));
    }

    // Ash expects the load to finish after this call returns.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, std::move(callback));

    return window_.get();
  }

  aura::Window* GetKeyboardWindow() const override { return window_.get(); }

  ui::GestureConsumer* GetGestureConsumer() const override {
    return GetKeyboardWindow();
  }

  ui::InputMethod* GetInputMethod() override { return input_method_; }

  void ReloadKeyboardIfNeeded() override {}

 private:
  std::unique_ptr<aura::Window> window_;
  raw_ptr<ui::InputMethod> input_method_;
};

}  // namespace

LumenKeyboardUIFactory::LumenKeyboardUIFactory(ui::InputMethod* input_method)
    : input_method_(input_method) {}

LumenKeyboardUIFactory::~LumenKeyboardUIFactory() = default;

std::unique_ptr<keyboard::KeyboardUI>
LumenKeyboardUIFactory::CreateKeyboardUI() {
  return std::make_unique<LumenKeyboardUI>(input_method_);
}

}  // namespace kibaos
