// Copyright 2014 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "ui/views/controls/menu/menu_config.h"

namespace views {

void MenuConfig::InitPlatform() {
  // KibaOS menus use the rounded rows from the design sheet.
  item_corner_radius = 12;
}

}  // namespace views
