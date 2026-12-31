// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/settings/display_page.h"

#include <cmath>
#include <memory>
#include <utility>

#include "ash/public/cpp/night_light_controller.h"
#include "ash/shell.h"
#include "ash/system/night_light/night_light_controller_impl.h"
#include "base/functional/bind.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "lumen/settings/settings_common.h"
#include "ui/display/display.h"
#include "ui/display/manager/display_manager.h"
#include "ui/display/screen.h"
#include "ui/gfx/geometry/size.h"
#include "ui/views/layout/box_layout_view.h"

namespace kibaos::settings {

namespace {

std::u16string DisplayName(const display::Display& display, size_t index) {
  std::u16string name = base::UTF8ToUTF16(display.label());
  if (name.empty()) {
    name = u"Display " + base::NumberToString16(static_cast<int>(index + 1));
  }
  return name;
}

}  // namespace

DisplayPage::DisplayPage() = default;
DisplayPage::~DisplayPage() = default;

std::u16string DisplayPage::Title() const {
  return u"Display";
}

std::vector<std::u16string> DisplayPage::Keywords() const {
  return {u"night light", u"monitor", u"screen", u"resolution", u"mirror",
          u"scale", u"brightness"};
}

void DisplayPage::Build(views::View* parent) {
  auto* column = static_cast<views::BoxLayoutView*>(parent);
  auto* display = AddCard(column, u"Display");
  display_status_ = AddStatusLabel(display, u"Checking displays...");

  auto* night_light_row = AddRow(display, u"Night Light");
  night_light_toggle_ = AddToggle(
      night_light_row, u"Night Light",
      base::BindRepeating(&DisplayPage::OnNightLightToggle,
                          weak_factory_.GetWeakPtr()));

  mirror_row_ = AddRow(display, u"Mirror displays");
  mirror_row_->SetVisible(false);
  mirror_toggle_ = AddToggle(
      mirror_row_, u"Mirror displays",
      base::BindRepeating(&DisplayPage::OnMirrorToggle,
                          weak_factory_.GetWeakPtr()));
}

void DisplayPage::Refresh() {
  if (!display_status_ || !night_light_toggle_ || !mirror_row_ ||
      !mirror_toggle_) {
    return;
  }
  display::DisplayManager* display_manager =
      ash::Shell::HasInstance() ? ash::Shell::Get()->display_manager()
                                : nullptr;
  if (!display_manager) {
    display_status_->SetText(u"Display information is not available.");
    night_light_toggle_->SetEnabled(false);
    night_light_toggle_->SetIsOn(false);
    mirror_row_->SetVisible(false);
    return;
  }

  const auto& displays = display_manager->active_display_list();
  const display::Display primary_display =
      display::Screen::Get() ? display::Screen::Get()->GetPrimaryDisplay()
                             : display::Display();
  std::u16string status;
  for (size_t i = 0; i < displays.size(); ++i) {
    const display::Display& display = displays[i];
    if (!status.empty()) {
      status += u"\n";
    }
    status += DisplayName(display, i);
    const gfx::Size dip_size = display.bounds().size();
    const gfx::Size pixel_size = display.GetSizeInPixel();
    status += u" - " + base::NumberToString16(dip_size.width()) + u"x" +
              base::NumberToString16(dip_size.height());
    if (pixel_size != dip_size) {
      status += u" (";
      status += base::NumberToString16(pixel_size.width()) + u"x" +
                base::NumberToString16(pixel_size.height()) + u" px)";
    }
    const float scale = display.device_scale_factor();
    status += u", " +
              base::NumberToString16(
                  static_cast<int>(std::lround(scale * 100.0f))) +
              u"% scale";
    if (primary_display.is_valid() && primary_display.id() == display.id()) {
      status += u", primary";
    }
  }
  if (status.empty()) {
    status = u"No active display.";
  }
  if (display_manager->IsInMirrorMode()) {
    status += u"\nMirroring is on.";
  }
  display_status_->SetText(status);

  ash::NightLightControllerImpl* night_light =
      ash::Shell::HasInstance() ? ash::Shell::Get()->night_light_controller()
                                : nullptr;
  const bool night_light_available = night_light != nullptr;
  night_light_toggle_->SetEnabled(night_light_available);
  night_light_toggle_->SetIsOn(night_light_available &&
                               night_light->IsNightLightEnabled());

  const bool can_mirror = display_manager->num_connected_displays() > 1;
  mirror_row_->SetVisible(can_mirror);
  if (can_mirror) {
    mirror_toggle_->SetIsOn(display_manager->IsInMirrorMode());
  }
}

void DisplayPage::OnNightLightToggle() {
  ash::NightLightControllerImpl* night_light =
      ash::Shell::HasInstance() ? ash::Shell::Get()->night_light_controller()
                                : nullptr;
  if (!night_light) {
    Refresh();
    return;
  }
  night_light->Toggle();
  Refresh();
}

void DisplayPage::OnMirrorToggle() {
  display::DisplayManager* display_manager =
      ash::Shell::HasInstance() ? ash::Shell::Get()->display_manager()
                                : nullptr;
  if (!display_manager || display_manager->num_connected_displays() <= 1) {
    Refresh();
    return;
  }
  display_manager->SetMirrorMode(
      display_manager->IsInMirrorMode() ? display::MirrorMode::kOff
                                        : display::MirrorMode::kNormal,
      std::nullopt);
  Refresh();
}

}  // namespace kibaos::settings
