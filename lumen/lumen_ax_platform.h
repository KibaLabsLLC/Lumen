// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_LUMEN_AX_PLATFORM_H_
#define LUMEN_LUMEN_AX_PLATFORM_H_

#include "ui/accessibility/platform/ax_platform.h"

namespace kibaos {

class LumenAXPlatform : public ui::AXPlatform::Delegate {
 public:
  LumenAXPlatform() : ax_platform_(*this) {}
  LumenAXPlatform(const LumenAXPlatform&) = delete;
  LumenAXPlatform& operator=(const LumenAXPlatform&) = delete;
  ~LumenAXPlatform() override = default;

  ui::AXMode GetAccessibilityMode() override { return ui::AXMode(); }

 private:
  ui::AXPlatform ax_platform_;
};

}  // namespace kibaos

#endif  // LUMEN_LUMEN_AX_PLATFORM_H_
