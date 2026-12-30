// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/wayland/lde_input.h"

#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "base/logging.h"

namespace kibaos {

namespace {

// Wayland's wl_pointer.axis reports 10 units per wheel click.
constexpr double kWheelDetentUnits = 10.0;

// Linux high-resolution wheel events report 120 units per wheel click.
constexpr double kHiResWheelDetentUnits = 120.0;

// Two-finger touchpad scrolling: one wheel step for each this many device
// units of two-finger movement (about 2 mm on a 40 units/mm touchpad).
constexpr double kTouchScrollStepUnits = 16.0;

template <size_t N>
bool TestBit(const uint8_t (&bits)[N], int bit) {
  if (bit < 0) {
    return false;
  }
  const size_t index = static_cast<size_t>(bit) / 8;
  return index < N && (bits[index] & (1u << (bit % 8))) != 0;
}

// Pointer buttons (mouse buttons, side buttons). BTN_0..BTN_9 and the other
// button ranges below BTN_JOYSTICK are not part of the pointer protocol.
bool IsPointerButton(uint32_t code) {
  return code >= BTN_MOUSE && code < BTN_JOYSTICK;
}

// Keyboard keys are below BTN_MISC; the button codes above it belong to
// pointers and other devices.
bool IsKeyCode(uint32_t code) {
  return code > KEY_RESERVED && code < BTN_MISC;
}

// Reads the udev WL_OUTPUT property for the evdev node behind |fd|. udev
// stores the properties of char device 13:<minor> as E:KEY=value lines in
// /run/udev/data/c13:<minor>; WL_OUTPUT names the output the touchscreen is
// attached to (e.g. HDMI-A-1), the same property libinput exposes through
// libinput_device_get_output_name(). Returns an empty string when udev did
// not set the property or its database is not readable.
std::string ReadUdevOutputName(int fd) {
  struct stat st = {};
  if (fstat(fd, &st) != 0 || !S_ISCHR(st.st_mode)) {
    return std::string();
  }
  const std::string db_path = "/run/udev/data/c" +
                              std::to_string(major(st.st_rdev)) + ":" +
                              std::to_string(minor(st.st_rdev));
  const int db_fd = open(db_path.c_str(), O_RDONLY | O_CLOEXEC);
  if (db_fd < 0) {
    return std::string();
  }
  std::string data;
  char buffer[4096];
  for (;;) {
    const ssize_t bytes = read(db_fd, buffer, sizeof(buffer));
    if (bytes > 0) {
      data.append(buffer, static_cast<size_t>(bytes));
      if (data.size() >= (1u << 20)) {
        break;
      }
      continue;
    }
    if (bytes < 0 && errno == EINTR) {
      continue;
    }
    break;
  }
  close(db_fd);

  constexpr char kPrefix[] = "E:WL_OUTPUT=";
  constexpr size_t kPrefixLength = sizeof(kPrefix) - 1;
  size_t line_start = 0;
  while (line_start < data.size()) {
    size_t line_end = data.find('\n', line_start);
    if (line_end == std::string::npos) {
      line_end = data.size();
    }
    if (line_end - line_start >= kPrefixLength &&
        data.compare(line_start, kPrefixLength, kPrefix) == 0) {
      std::string output = data.substr(line_start + kPrefixLength,
                                       line_end - line_start - kPrefixLength);
      if (!output.empty() && output.back() == '\r') {
        output.pop_back();
      }
      return output;
    }
    line_start = line_end + 1;
  }
  return std::string();
}

}  // namespace

LdeInput::LdeInput() = default;

LdeInput::~LdeInput() {
  Stop();
}

bool LdeInput::Start(Callbacks callbacks) {
  Stop();
  callbacks_ = std::move(callbacks);

  DIR* dir = opendir("/dev/input");
  if (!dir) {
    PLOG(WARNING) << "No /dev/input directory; the seat has no input devices.";
    return false;
  }

  while (struct dirent* entry = readdir(dir)) {
    if (strncmp(entry->d_name, "event", 5) != 0) {
      continue;
    }
    const std::string path = std::string("/dev/input/") + entry->d_name;
    int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
      continue;
    }

    uint8_t ev_bits[(EV_MAX + 7) / 8] = {};
    if (ioctl(fd, EVIOCGBIT(0, sizeof(ev_bits)), ev_bits) < 0) {
      close(fd);
      continue;
    }

    uint8_t key_bits[(KEY_MAX + 7) / 8] = {};
    const bool has_keys =
        TestBit(ev_bits, EV_KEY) &&
        ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(key_bits)), key_bits) >= 0;
    uint8_t rel_bits[(REL_MAX + 7) / 8] = {};
    const bool has_rel =
        TestBit(ev_bits, EV_REL) &&
        ioctl(fd, EVIOCGBIT(EV_REL, sizeof(rel_bits)), rel_bits) >= 0;
    uint8_t abs_bits[(ABS_MAX + 7) / 8] = {};
    const bool has_abs =
        TestBit(ev_bits, EV_ABS) &&
        ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(abs_bits)), abs_bits) >= 0;
    const bool has_abs_xy =
        has_abs && TestBit(abs_bits, ABS_X) && TestBit(abs_bits, ABS_Y);
    const bool has_mt_xy =
        has_abs && TestBit(abs_bits, ABS_MT_POSITION_X) &&
        TestBit(abs_bits, ABS_MT_POSITION_Y);
    const bool has_rel_xy = has_rel && TestBit(rel_bits, REL_X) &&
                            TestBit(rel_bits, REL_Y);

    uint8_t prop_bits[(INPUT_PROP_MAX + 7) / 8] = {};
    const bool has_props =
        ioctl(fd, EVIOCGPROP(sizeof(prop_bits)), prop_bits) >= 0;
    const bool prop_direct =
        has_props && TestBit(prop_bits, INPUT_PROP_DIRECT);
    const bool prop_pointer =
        has_props && TestBit(prop_bits, INPUT_PROP_POINTER);
    const bool prop_buttonpad =
        has_props && TestBit(prop_bits, INPUT_PROP_BUTTONPAD);
    const bool has_btn_touch = has_keys && TestBit(key_bits, BTN_TOUCH);
    const bool has_touchpad_tools =
        has_keys && (TestBit(key_bits, BTN_TOOL_FINGER) ||
                     TestBit(key_bits, BTN_TOOL_DOUBLETAP) ||
                     TestBit(key_bits, BTN_TOOL_TRIPLETAP) ||
                     TestBit(key_bits, BTN_TOOL_QUADTAP));

    // A keyboard has letter keys; buttons such as BTN_LEFT are above BTN_MISC
    // and are not counted. A relative mouse has relative X and Y axes. A
    // device with absolute or multitouch axes is a touchscreen when it is not
    // a touchpad: INPUT_PROP_DIRECT marks it, or it has touch markers (BTN_TOUCH
    // or MT axes) and none of the touchpad markers (INPUT_PROP_POINTER,
    // INPUT_PROP_BUTTONPAD or touchpad tool keys). It is a touchpad when it
    // has touchpad markers or touch markers. Absolute X/Y with none of those
    // markers is an absolute pointer (a VM tablet, a drawing tablet): it gets
    // no touch state and moves the pointer to the reported position. A
    // joystick with ABS_X/ABS_Y is not a pointer. A touchpad and an absolute
    // pointer count as pointers, so their buttons and motion reach the seat as
    // pointer events.
    const bool keyboard = has_keys && TestBit(key_bits, KEY_A) &&
                          TestBit(key_bits, KEY_Z) && TestBit(key_bits, KEY_SPACE);
    const bool has_touch_axes = has_abs_xy || has_mt_xy;
    const bool marked_touchpad =
        prop_pointer || prop_buttonpad || has_touchpad_tools;
    const bool touch_axes_for_pointer = has_touch_axes && !has_rel_xy;
    const bool touchscreen =
        touch_axes_for_pointer &&
        (prop_direct || ((has_btn_touch || has_mt_xy) && !marked_touchpad));
    // A touchpad always reports touch markers (BTN_TOUCH, MT axes or the
    // touchpad tool keys). INPUT_PROP_POINTER alone is not enough: HID mice and
    // VM tablets set it too, and those are absolute pointers without touches.
    const bool touchpad = touch_axes_for_pointer && !touchscreen &&
                          (has_btn_touch || has_mt_xy || has_touchpad_tools);
    const bool has_joystick_buttons =
        has_keys &&
        (TestBit(key_bits, BTN_TRIGGER) || TestBit(key_bits, BTN_GAMEPAD));
    const bool absolute_pointer = has_abs_xy && !has_rel_xy &&
                                  !touchscreen && !touchpad &&
                                  !has_joystick_buttons;
    const bool pointer = has_rel_xy || touchpad || absolute_pointer;

    char name[256] = {};
    ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
    const std::string device_name = name[0] ? name : path;

    if (!keyboard && !pointer && !touchscreen) {
      VLOG(1) << "Skipping input device " << device_name
              << " (neither a pointer, a touchpad, a touchscreen nor a "
                 "keyboard).";
      close(fd);
      continue;
    }

    // Grabbing keeps the virtual console from also reading the keys. A device
    // that cannot be grabbed still works for the compositor, so only warn.
    if (ioctl(fd, EVIOCGRAB, 1) != 0) {
      PLOG(WARNING) << "Could not grab input device " << device_name
                    << "; the console may also see its events";
    }

    Device device;
    device.fd = fd;
    device.index = static_cast<int>(devices_.size());
    device.name = device_name;
    device.keyboard = keyboard;
    device.pointer = pointer;
    device.touchpad = touchpad;
    device.touchscreen = touchscreen;
    device.absolute_pointer = absolute_pointer;
    // Multitouch slot tracking needs the position axes and tracking ids. A
    // touchpad or touchscreen without them falls back to BTN_TOUCH and slot 0.
    device.has_mt = has_mt_xy && TestBit(abs_bits, ABS_MT_TRACKING_ID);
    // A touchscreen with MT position axes but no tracking ids speaks protocol
    // A: each contact ends with SYN_MT_REPORT and the frame with SYN_REPORT.
    device.mt_protocol_a = touchscreen && has_mt_xy && !device.has_mt;
    if (touchscreen || absolute_pointer) {
      if (touchscreen) {
        device.output_name = ReadUdevOutputName(fd);
      }
      const int x_code =
          touchscreen && has_mt_xy ? ABS_MT_POSITION_X : ABS_X;
      const int y_code =
          touchscreen && has_mt_xy ? ABS_MT_POSITION_Y : ABS_Y;
      auto read_range = [&](int code, int32_t* minimum, int32_t* maximum) {
        struct input_absinfo info {};
        if (ioctl(fd, EVIOCGABS(code), &info) != 0 ||
            info.maximum <= info.minimum) {
          return false;
        }
        *minimum = info.minimum;
        *maximum = info.maximum;
        return true;
      };
      if (!read_range(x_code, &device.abs_min_x, &device.abs_max_x) ||
          !read_range(y_code, &device.abs_min_y, &device.abs_max_y)) {
        device.abs_min_x = 0;
        device.abs_max_x = 1;
        device.abs_min_y = 0;
        device.abs_max_y = 1;
        LOG(WARNING) << (touchscreen ? "Touchscreen " : "Absolute pointer ")
                     << device_name
                     << " has no usable axis range; coordinates are "
                        "clamped to the reported values.";
      }
    }
#ifdef REL_WHEEL_HI_RES
    device.hi_res_vertical =
        has_rel && TestBit(rel_bits, REL_WHEEL_HI_RES);
#endif
#ifdef REL_HWHEEL_HI_RES
    device.hi_res_horizontal =
        has_rel && TestBit(rel_bits, REL_HWHEEL_HI_RES);
#endif
    if (touchscreen) {
      TouchscreenInfo info;
      info.device = device.index;
      info.name = device_name;
      info.output_name = device.output_name;
      touchscreens_.push_back(std::move(info));
    }
    devices_.push_back(std::move(device));
    fds_.push_back(fd);
    UpdateCapabilities();
    LOG(INFO) << "Input device: " << device_name
              << (keyboard ? " (keyboard)" : "")
              << (pointer && !touchpad && !absolute_pointer ? " (pointer)"
                                                           : "")
              << (touchpad ? " (touchpad)" : "")
              << (absolute_pointer ? " (absolute pointer)" : "")
              << (touchscreen ? " (touchscreen)" : "")
              << (touchscreen && !touchscreens_.back().output_name.empty()
                      ? " on output " + touchscreens_.back().output_name
                      : "");
  }
  closedir(dir);

  if (devices_.empty()) {
    LOG(WARNING) << "No usable /dev/input device; the seat forwards no input.";
    return false;
  }
  return true;
}

void LdeInput::Stop() {
  for (Device& device : devices_) {
    if (device.fd >= 0) {
      ioctl(device.fd, EVIOCGRAB, 0);
      close(device.fd);
      device.fd = -1;
    }
  }
  devices_.clear();
  touchscreens_.clear();
  fds_.clear();
  callbacks_ = Callbacks();
  has_keyboard_ = false;
  has_pointer_ = false;
  has_touch_ = false;
  pending_dx_ = 0;
  pending_dy_ = 0;
}

LdeInput::Device* LdeInput::FindDevice(int fd) {
  for (Device& device : devices_) {
    if (device.fd == fd) {
      return &device;
    }
  }
  return nullptr;
}

void LdeInput::UpdateCapabilities() {
  has_keyboard_ = false;
  has_pointer_ = false;
  has_touch_ = false;
  for (const Device& device : devices_) {
    if (device.disconnected) {
      continue;
    }
    has_keyboard_ = has_keyboard_ || device.keyboard;
    has_pointer_ = has_pointer_ || device.pointer;
    has_touch_ = has_touch_ || device.touchscreen;
  }
}

void LdeInput::ResetTouchState(Device* device) {
  if (!device) {
    return;
  }
  for (TouchSlot& slot : device->slots) {
    slot.active = false;
    slot.tracking_id = -1;
    slot.reported = false;
    slot.reported_id = -1;
    slot.reported_x = 0;
    slot.reported_y = 0;
  }
  device->current_slot = 0;
  device->mt_pending_x = 0;
  device->mt_pending_y = 0;
  device->mt_has_pending = false;
  device->mt_report_count = 0;
  device->btn_touch = false;
  device->touch_state_valid = false;
  device->last_touch_count = 0;
  device->last_center_x = 0;
  device->last_center_y = 0;
  device->scroll_acc_x = 0;
  device->scroll_acc_y = 0;
}

void LdeInput::CancelTouch(Device* device) {
  if (!device || !device->touchscreen) {
    return;
  }
  bool had_contacts = false;
  for (const TouchSlot& slot : device->slots) {
    if (slot.reported) {
      had_contacts = true;
      break;
    }
  }
  if (had_contacts && !callbacks_.on_touch_cancel.is_null()) {
    callbacks_.on_touch_cancel.Run(device->index);
  }
  ResetTouchState(device);
}

void LdeInput::HandleTouchAbs(Device* device, uint32_t code, int32_t value) {
  switch (code) {
    case ABS_MT_SLOT:
      if (device->has_mt && value >= 0 && value < kMaxTouchSlots) {
        device->current_slot = value;
      }
      break;
    case ABS_MT_TRACKING_ID:
      if (device->has_mt) {
        TouchSlot& slot = device->slots[device->current_slot];
        // -1 means the finger left this slot; any other id means it is down.
        slot.active = value >= 0;
        slot.tracking_id = value;
      }
      break;
    case ABS_MT_POSITION_X:
    case ABS_MT_POSITION_Y: {
      if (device->mt_protocol_a) {
        if (code == ABS_MT_POSITION_X) {
          device->mt_pending_x = value;
        } else {
          device->mt_pending_y = value;
        }
        device->mt_has_pending = true;
        break;
      }
      const int slot_index = device->has_mt ? device->current_slot : 0;
      TouchSlot& slot = device->slots[slot_index];
      if (code == ABS_MT_POSITION_X) {
        slot.x = value;
      } else {
        slot.y = value;
      }
      if (!device->has_mt && device->btn_touch) {
        slot.active = true;
        if (slot.tracking_id < 0) {
          slot.tracking_id = 0;
        }
      }
      break;
    }
    case ABS_X:
    case ABS_Y: {
      // With multitouch slots the MT events are authoritative; the legacy
      // single-touch axes duplicate the first finger.
      if (device->has_mt || device->mt_protocol_a) {
        break;
      }
      TouchSlot& slot = device->slots[0];
      if (code == ABS_X) {
        slot.x = value;
      } else {
        slot.y = value;
      }
      if (device->btn_touch) {
        slot.active = true;
        if (slot.tracking_id < 0) {
          slot.tracking_id = 0;
        }
      }
      break;
    }
    default:
      break;
  }
}

double LdeInput::NormalizeTouchX(const Device& device, int32_t value) const {
  if (device.abs_max_x <= device.abs_min_x) {
    return 0.0;
  }
  const double normalized =
      static_cast<double>(value - device.abs_min_x) /
      static_cast<double>(device.abs_max_x - device.abs_min_x);
  return std::clamp(normalized, 0.0, 1.0);
}

double LdeInput::NormalizeTouchY(const Device& device, int32_t value) const {
  if (device.abs_max_y <= device.abs_min_y) {
    return 0.0;
  }
  const double normalized =
      static_cast<double>(value - device.abs_min_y) /
      static_cast<double>(device.abs_max_y - device.abs_min_y);
  return std::clamp(normalized, 0.0, 1.0);
}

void LdeInput::ProcessMtReport(Device* device) {
  if (!device || !device->mt_protocol_a || !device->mt_has_pending) {
    return;
  }
  if (device->mt_report_count < kMaxTouchSlots) {
    TouchSlot& slot = device->slots[device->mt_report_count];
    slot.x = device->mt_pending_x;
    slot.y = device->mt_pending_y;
    slot.tracking_id = device->mt_report_count;
    slot.active = true;
    ++device->mt_report_count;
  }
  device->mt_has_pending = false;
}

void LdeInput::ProcessTouchscreenFrame(Device* device) {
  if (!device || !device->touchscreen) {
    return;
  }
  bool changed = false;
  // Lift or replace contacts first, so a reused slot sends up before down.
  for (TouchSlot& slot : device->slots) {
    if (!slot.reported) {
      continue;
    }
    if (!slot.active || slot.tracking_id != slot.reported_id) {
      if (!callbacks_.on_touch_up.is_null()) {
        callbacks_.on_touch_up.Run(device->index, slot.reported_id);
      }
      slot.reported = false;
      slot.reported_id = -1;
      slot.reported_x = 0;
      slot.reported_y = 0;
      changed = true;
    }
  }
  // Then report new contacts and moves of the ones still down.
  for (TouchSlot& slot : device->slots) {
    if (!slot.active || slot.tracking_id < 0) {
      continue;
    }
    const double x = NormalizeTouchX(*device, slot.x);
    const double y = NormalizeTouchY(*device, slot.y);
    if (!slot.reported) {
      slot.reported = true;
      slot.reported_id = slot.tracking_id;
      slot.reported_x = slot.x;
      slot.reported_y = slot.y;
      if (!callbacks_.on_touch_down.is_null()) {
        callbacks_.on_touch_down.Run(device->index, slot.tracking_id, x, y);
      }
      changed = true;
    } else if (slot.x != slot.reported_x || slot.y != slot.reported_y) {
      slot.reported_x = slot.x;
      slot.reported_y = slot.y;
      if (!callbacks_.on_touch_motion.is_null()) {
        callbacks_.on_touch_motion.Run(device->index, slot.tracking_id, x, y);
      }
      changed = true;
    }
  }
  if (changed && !callbacks_.on_touch_frame.is_null()) {
    callbacks_.on_touch_frame.Run();
  }
}

void LdeInput::ProcessTouchFrame(Device* device) {
  if (!device) {
    return;
  }
  if (device->touchscreen) {
    if (device->mt_protocol_a) {
      // Contacts not seen in this frame lifted. Their ids are the slot index.
      for (int i = device->mt_report_count; i < kMaxTouchSlots; ++i) {
        device->slots[i].active = false;
      }
      device->mt_report_count = 0;
      device->mt_has_pending = false;
    }
    ProcessTouchscreenFrame(device);
    return;
  }
  if (!device->touchpad) {
    return;
  }
  int count = 0;
  double sum_x = 0;
  double sum_y = 0;
  for (const TouchSlot& slot : device->slots) {
    if (!slot.active) {
      continue;
    }
    ++count;
    sum_x += slot.x;
    sum_y += slot.y;
  }
  if (count == 0) {
    device->touch_state_valid = false;
    device->last_touch_count = 0;
    device->scroll_acc_x = 0;
    device->scroll_acc_y = 0;
    return;
  }
  const double center_x = sum_x / count;
  const double center_y = sum_y / count;
  if (!device->touch_state_valid || count != device->last_touch_count) {
    // First frame, or a finger went down or up: start again from here so the
    // pointer and the scroll position do not jump.
    device->touch_state_valid = true;
    device->last_touch_count = count;
    device->last_center_x = center_x;
    device->last_center_y = center_y;
    device->scroll_acc_x = 0;
    device->scroll_acc_y = 0;
    return;
  }
  const double dx = center_x - device->last_center_x;
  const double dy = center_y - device->last_center_y;
  device->last_center_x = center_x;
  device->last_center_y = center_y;
  if (count == 1) {
    // One finger: relative pointer motion, 1:1 in device units. It is flushed
    // with any mouse motion at the next SYN_REPORT.
    pending_dx_ += dx;
    pending_dy_ += dy;
    device->scroll_acc_x = 0;
    device->scroll_acc_y = 0;
    return;
  }
  // Two or more fingers: scroll. Fingers moving down or right give positive
  // Wayland axis values (scroll down or right), one wheel step per
  // kTouchScrollStepUnits of motion.
  device->scroll_acc_x += dx;
  device->scroll_acc_y += dy;
  while (device->scroll_acc_y >= kTouchScrollStepUnits) {
    device->scroll_acc_y -= kTouchScrollStepUnits;
    if (!callbacks_.on_pointer_axis.is_null()) {
      callbacks_.on_pointer_axis.Run(kAxisVertical, kWheelDetentUnits);
    }
  }
  while (device->scroll_acc_y <= -kTouchScrollStepUnits) {
    device->scroll_acc_y += kTouchScrollStepUnits;
    if (!callbacks_.on_pointer_axis.is_null()) {
      callbacks_.on_pointer_axis.Run(kAxisVertical, -kWheelDetentUnits);
    }
  }
  while (device->scroll_acc_x >= kTouchScrollStepUnits) {
    device->scroll_acc_x -= kTouchScrollStepUnits;
    if (!callbacks_.on_pointer_axis.is_null()) {
      callbacks_.on_pointer_axis.Run(kAxisHorizontal, kWheelDetentUnits);
    }
  }
  while (device->scroll_acc_x <= -kTouchScrollStepUnits) {
    device->scroll_acc_x += kTouchScrollStepUnits;
    if (!callbacks_.on_pointer_axis.is_null()) {
      callbacks_.on_pointer_axis.Run(kAxisHorizontal, -kWheelDetentUnits);
    }
  }
}

void LdeInput::ReadEvents(int fd) {
  Device* device = FindDevice(fd);
  if (!device || device->disconnected) {
    return;
  }

  struct input_event events[64];
  bool dropped = false;
  for (;;) {
    const ssize_t bytes = read(fd, events, sizeof(events));
    if (bytes < 0) {
      if (errno == EINTR) {
        continue;
      }
      if (errno == EAGAIN || errno == EWOULDBLOCK) {
        return;
      }
      if (errno == ENODEV || errno == ENXIO) {
        // The device was unplugged. Close it so the event loop stops waking
        // on a dead descriptor; the server keeps its event source until Stop.
        LOG(WARNING) << "Input device " << device->name << " went away.";
        CancelTouch(device);
        close(device->fd);
        device->fd = -1;
        device->disconnected = true;
        pending_dx_ = 0;
        pending_dy_ = 0;
        UpdateCapabilities();
        return;
      }
      VLOG(1) << "Input read error on " << device->name << ": "
              << std::strerror(errno);
      return;
    }
    if (bytes == 0) {
      return;
    }
    if (bytes % static_cast<ssize_t>(sizeof(struct input_event)) != 0) {
      VLOG(1) << "Short input event record on " << device->name << ".";
    }
    const size_t count =
        static_cast<size_t>(bytes) / sizeof(struct input_event);
    for (size_t i = 0; i < count; ++i) {
      const struct input_event& event = events[i];
      switch (event.type) {
        case EV_SYN:
          if (event.code == SYN_DROPPED) {
            // The kernel dropped events because its buffer overflowed. Skip
            // everything until the next SYN_REPORT, then start fresh.
            dropped = true;
            pending_dx_ = 0;
            pending_dy_ = 0;
            device->abs_pointer_dirty = false;
            if (device->touchpad) {
              ResetTouchState(device);
            } else if (device->touchscreen) {
              CancelTouch(device);
            }
          } else if (event.code == SYN_MT_REPORT) {
            if (!dropped) {
              ProcessMtReport(device);
            }
          } else if (event.code == SYN_REPORT) {
            if (!dropped) {
              if (device->touchpad || device->touchscreen) {
                ProcessTouchFrame(device);
              }
              if (device->absolute_pointer) {
                FlushAbsolutePointer(device);
              }
              FlushPointerMotion();
            }
            dropped = false;
          }
          break;
        case EV_REL: {
          if (dropped || !device->pointer) {
            break;
          }
          // Wayland's axis sign is positive down or right. REL_WHEEL counts
          // away from the user (up), so the vertical value is negated;
          // REL_HWHEEL counts right, which matches the horizontal sign.
          if (event.code == REL_X) {
            pending_dx_ += event.value;
#ifdef REL_WHEEL_HI_RES
          } else if (event.code == REL_WHEEL_HI_RES) {
            if (!callbacks_.on_pointer_axis.is_null()) {
              callbacks_.on_pointer_axis.Run(
                  kAxisVertical,
                  -event.value * kWheelDetentUnits /
                      kHiResWheelDetentUnits);
            }
#endif
          } else if (event.code == REL_WHEEL) {
            if (!device->hi_res_vertical &&
                !callbacks_.on_pointer_axis.is_null()) {
              callbacks_.on_pointer_axis.Run(
                  kAxisVertical, -event.value * kWheelDetentUnits);
            }
          } else if (event.code == REL_Y) {
            pending_dy_ += event.value;
#ifdef REL_HWHEEL_HI_RES
          } else if (event.code == REL_HWHEEL_HI_RES) {
            if (!callbacks_.on_pointer_axis.is_null()) {
              callbacks_.on_pointer_axis.Run(
                  kAxisHorizontal,
                  event.value * kWheelDetentUnits / kHiResWheelDetentUnits);
            }
#endif
          } else if (event.code == REL_HWHEEL) {
            if (!device->hi_res_horizontal &&
                !callbacks_.on_pointer_axis.is_null()) {
              callbacks_.on_pointer_axis.Run(
                  kAxisHorizontal, event.value * kWheelDetentUnits);
            }
          }
          break;
        }
        case EV_ABS:
          if (dropped) {
            break;
          }
          if (device->absolute_pointer) {
            if (event.code == ABS_X) {
              device->abs_pointer_x = event.value;
              device->has_abs_pointer_x = true;
              device->abs_pointer_dirty = true;
            } else if (event.code == ABS_Y) {
              device->abs_pointer_y = event.value;
              device->has_abs_pointer_y = true;
              device->abs_pointer_dirty = true;
            }
            break;
          }
          if (!device->touchpad && !device->touchscreen) {
            break;
          }
          HandleTouchAbs(device, static_cast<uint32_t>(event.code),
                         event.value);
          break;
        case EV_KEY:
          if (dropped) {
            break;
          }
          if (device->touchscreen && event.code == BTN_TOUCH) {
            // BTN_TOUCH marks the touch surface itself, not a button. For a
            // touchscreen, a lift ends every active contact; MT tracking ids
            // normally arrive in the same frame and leave the slot inactive
            // before this runs or keep it inactive after.
            if (event.value != 0) {
              device->btn_touch = true;
              if (!device->has_mt && !device->mt_protocol_a) {
                device->slots[0].active = true;
                device->slots[0].tracking_id = 0;
              }
            } else {
              device->btn_touch = false;
              for (TouchSlot& slot : device->slots) {
                slot.active = false;
              }
            }
            break;
          }
          if (device->touchpad && event.code == BTN_TOUCH) {
            // BTN_TOUCH marks the touch surface itself, not a clickpad
            // button, so it is never forwarded as a pointer button or key.
            if (event.value != 0) {
              device->btn_touch = true;
              if (!device->has_mt) {
                device->slots[0].active = true;
              }
            } else {
              // The last finger lifted: forget every tracked slot.
              ResetTouchState(device);
            }
            break;
          }
          if ((device->touchpad || device->touchscreen) &&
              event.code >= BTN_TOOL_PEN && event.code <= BTN_TOUCH) {
            // BTN_TOOL_* finger-count reports are not pointer buttons.
            break;
          }
          if (IsPointerButton(static_cast<uint32_t>(event.code))) {
            if (device->pointer && !callbacks_.on_pointer_button.is_null()) {
              callbacks_.on_pointer_button.Run(
                  static_cast<uint32_t>(event.code), event.value != 0);
            }
          } else if (device->keyboard &&
                     IsKeyCode(static_cast<uint32_t>(event.code))) {
            if (!callbacks_.on_key.is_null()) {
              callbacks_.on_key.Run(static_cast<uint32_t>(event.code),
                                    event.value != 0);
            }
          }
          break;
        default:
          break;
      }
    }
  }
}

void LdeInput::FlushAbsolutePointer(Device* device) {
  if (!device || !device->abs_pointer_dirty) {
    return;
  }
  device->abs_pointer_dirty = false;
  if (!device->has_abs_pointer_x || !device->has_abs_pointer_y) {
    return;
  }
  if (callbacks_.on_pointer_absolute.is_null()) {
    return;
  }
  const double x = NormalizeTouchX(*device, device->abs_pointer_x);
  const double y = NormalizeTouchY(*device, device->abs_pointer_y);
  callbacks_.on_pointer_absolute.Run(x, y);
}

void LdeInput::FlushPointerMotion() {
  if (pending_dx_ == 0 && pending_dy_ == 0) {
    return;
  }
  const double dx = pending_dx_;
  const double dy = pending_dy_;
  pending_dx_ = 0;
  pending_dy_ = 0;
  if (!callbacks_.on_pointer_motion.is_null()) {
    callbacks_.on_pointer_motion.Run(dx, dy);
  }
}

}  // namespace kibaos
