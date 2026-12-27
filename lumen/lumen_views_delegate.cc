// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/lumen_views_delegate.h"

#include "ui/views/layout/layout_provider.h"

namespace kibaos {

// The ViewsDelegate constructor installs this object as the process-wide
// instance and the destructor unregisters it, so no extra wiring is needed
// here.
LumenViewsDelegate::LumenViewsDelegate()
    : layout_provider_(std::make_unique<views::LayoutProvider>()) {}

LumenViewsDelegate::~LumenViewsDelegate() = default;

std::string LumenViewsDelegate::GetApplicationName() {
  return "KibaOS";
}

}  // namespace kibaos
