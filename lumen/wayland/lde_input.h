// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_WAYLAND_LDE_INPUT_H_
#define LUMEN_WAYLAND_LDE_INPUT_H_

#include <stdint.h>

#include <string>
#include <vector>

#include "base/functional/callback.h"

namespace kibaos {

// Raw evdev input for the server-owned session: opens the /dev/input/event*
// nodes, grabs them so the virtual console does not also read them, and turns
// kernel events into pointer and keyboard callbacks.
//
// The reader is deliberately small: relative pointers (mice) and keyboards
// only. Absolute devices (touchscreens, tablets, touchpads that report only
// absolute positions) are skipped until a pointer-acceleration and gesture
// layer lands. It runs on the server thread; the server polls the device fds on
// its Wayland event loop and calls ReadEvents() for the readable one.
class LdeInput {
 public:
  // Wayland's wl_pointer.axis values. The server casts these to wl_pointer axis
  // numbers when it sends the event.
  static constexpr uint32_t kAxisVertical = 0;
  static constexpr uint32_t kAxisHorizontal = 1;

  struct Callbacks {
    // One SYN_REPORT worth of relative motion, in pixels.
    base::RepeatingCallback<void(double dx, double dy)> on_pointer_motion;
    // Linux evdev button code (BTN_LEFT, BTN_RIGHT, ...).
    base::RepeatingCallback<void(uint32_t button, bool pressed)>
        on_pointer_button;
    // |axis| is kAxisVertical or kAxisHorizontal; |value| is in Wayland units
    // (10 per wheel detent, positive is down or right).
    base::RepeatingCallback<void(uint32_t axis, double value)>
        on_pointer_axis;
    // Linux evdev key code (KEY_A, KEY_ENTER, ...). Kernel auto-repeat arrives
    // as another press, because the seat is version 3 and clients wait for the
    // compositor's repeat events.
    base::RepeatingCallback<void(uint32_t key, bool pressed)> on_key;
  };

  LdeInput();
  ~LdeInput();

  LdeInput(const LdeInput&) = delete;
  LdeInput& operator=(const LdeInput&) = delete;

  // Opens and grabs every usable /dev/input/event* device. Returns true when at
  // least one device was opened; has_keyboard() and has_pointer() say which
  // kinds of input are available.
  bool Start(Callbacks callbacks);
  void Stop();

  bool has_keyboard() const { return has_keyboard_; }
  bool has_pointer() const { return has_pointer_; }
  const std::vector<int>& fds() const { return fds_; }

  // Drains the readable device |fd| and runs the callbacks for its events.
  void ReadEvents(int fd);

 private:
  struct Device {
    int fd = -1;
    std::string name;
  };

  void FlushPointerMotion();

  Callbacks callbacks_;
  std::vector<Device> devices_;
  std::vector<int> fds_;
  bool has_keyboard_ = false;
  bool has_pointer_ = false;
  double pending_dx_ = 0;
  double pending_dy_ = 0;
};

}  // namespace kibaos

#endif  // LUMEN_WAYLAND_LDE_INPUT_H_
