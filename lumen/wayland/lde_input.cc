// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/wayland/lde_input.h"

#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>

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

bool TestBit(const uint8_t* bits, int bit) {
  return (bits[bit / 8] & (1u << (bit % 8))) != 0;
}

bool IsPointerButton(uint32_t code) {
  return code >= BTN_MOUSE && code < BTN_JOYSTICK;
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

    // A keyboard has letter keys; buttons such as BTN_LEFT are above BTN_MISC
    // and are not counted. A pointer has relative X and Y axes.
    const bool keyboard = has_keys && TestBit(key_bits, KEY_A) &&
                          TestBit(key_bits, KEY_Z) && TestBit(key_bits, KEY_SPACE);
    const bool pointer = has_rel && TestBit(rel_bits, REL_X) &&
                         TestBit(rel_bits, REL_Y);

    char name[256] = {};
    ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
    const std::string device_name = name[0] ? name : path;

    if (!keyboard && !pointer) {
      VLOG(1) << "Skipping input device " << device_name
              << " (neither a relative pointer nor a keyboard).";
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
    device.name = device_name;
    devices_.push_back(std::move(device));
    fds_.push_back(fd);
    has_keyboard_ = has_keyboard_ || keyboard;
    has_pointer_ = has_pointer_ || pointer;
    LOG(INFO) << "Input device: " << device_name
              << (keyboard ? " (keyboard)" : "")
              << (pointer ? " (pointer)" : "");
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
    }
  }
  devices_.clear();
  fds_.clear();
  has_keyboard_ = false;
  has_pointer_ = false;
  pending_dx_ = 0;
  pending_dy_ = 0;
}

void LdeInput::ReadEvents(int fd) {
  struct input_event events[64];
  for (;;) {
    const ssize_t bytes = read(fd, events, sizeof(events));
    if (bytes < 0) {
      if (errno == EINTR) {
        continue;
      }
      // EAGAIN means the device has no more events. Any other error means the
      // device went away; its fd stays polled harmlessly.
      return;
    }
    if (bytes == 0) {
      return;
    }
    const size_t count = static_cast<size_t>(bytes) / sizeof(struct input_event);
    for (size_t i = 0; i < count; ++i) {
      const struct input_event& event = events[i];
      switch (event.type) {
        case EV_SYN:
          if (event.code == SYN_REPORT) {
            FlushPointerMotion();
          }
          break;
        case EV_REL:
          if (event.code == REL_X) {
            pending_dx_ += event.value;
          } else if (event.code == REL_Y) {
            pending_dy_ += event.value;
          } else if (event.code == REL_WHEEL) {
            if (!callbacks_.on_pointer_axis.is_null()) {
              callbacks_.on_pointer_axis.Run(
                  kAxisVertical, event.value * kWheelDetentUnits);
            }
          } else if (event.code == REL_HWHEEL) {
            if (!callbacks_.on_pointer_axis.is_null()) {
              callbacks_.on_pointer_axis.Run(
                  kAxisHorizontal, event.value * kWheelDetentUnits);
            }
          }
          break;
        case EV_KEY:
          if (IsPointerButton(static_cast<uint32_t>(event.code))) {
            if (!callbacks_.on_pointer_button.is_null()) {
              callbacks_.on_pointer_button.Run(
                  static_cast<uint32_t>(event.code), event.value != 0);
            }
          } else if (event.code > 0 && event.code < BTN_MISC) {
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
