// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_LUMEN_KEYBOARD_UI_FACTORY_H_
#define LUMEN_LUMEN_KEYBOARD_UI_FACTORY_H_

#include <memory>

#include "ash/keyboard/ui/keyboard_ui_factory.h"
#include "base/memory/raw_ptr.h"

namespace ui {
class InputMethod;
}

namespace kibaos {

// Makes the window Ash draws the virtual keyboard in.
//
// Ash asks its embedder for this factory during shell start-up. Chrome answered
// with a keyboard served by the browser's IME; LDE answers with its own, so the
// shell gets a real window without any browser process.
class LumenKeyboardUIFactory : public keyboard::KeyboardUIFactory {
 public:
  explicit LumenKeyboardUIFactory(ui::InputMethod* input_method);
  ~LumenKeyboardUIFactory() override;

  LumenKeyboardUIFactory(const LumenKeyboardUIFactory&) = delete;
  LumenKeyboardUIFactory& operator=(const LumenKeyboardUIFactory&) = delete;

  // keyboard::KeyboardUIFactory implementation.
  std::unique_ptr<keyboard::KeyboardUI> CreateKeyboardUI() override;

 private:
  raw_ptr<ui::InputMethod> input_method_;
};

}  // namespace kibaos

#endif  // LUMEN_LUMEN_KEYBOARD_UI_FACTORY_H_
