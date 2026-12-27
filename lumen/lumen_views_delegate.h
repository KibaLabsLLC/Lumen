// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_LUMEN_VIEWS_DELEGATE_H_
#define LUMEN_LUMEN_VIEWS_DELEGATE_H_

#include <memory>
#include <string>

#include "ui/views/views_delegate.h"

namespace views {
class LayoutProvider;
}

namespace kibaos {

// KibaOS: ViewsDelegate for Lumen.
//
// Every Views framework embedder must install a ViewsDelegate before the first
// Widget is created; Ash creates shelf, system tray and window widgets during
// shell start-up. Chrome's implementation (ChromeViewsDelegate) lived in the
// removed chrome/ directory, so Lumen provides its own.
//
// The base class already implements the behaviour Lumen needs (default frame
// view, window placement, menu accelerator handling); only the application
// identity is overridden.
class LumenViewsDelegate : public views::ViewsDelegate {
 public:
  LumenViewsDelegate();

  LumenViewsDelegate(const LumenViewsDelegate&) = delete;
  LumenViewsDelegate& operator=(const LumenViewsDelegate&) = delete;

  ~LumenViewsDelegate() override;

  // views::ViewsDelegate:
  std::string GetApplicationName() override;

 private:
  std::unique_ptr<views::LayoutProvider> layout_provider_;
};

}  // namespace kibaos

#endif  // LUMEN_LUMEN_VIEWS_DELEGATE_H_
