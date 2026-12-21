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
// The reader is deliberately small: keyboards, relative pointers (mice) and
// touchpads. A touchpad is read from its evdev absolute multitouch events:
// one finger moves the pointer one-to-one in device units, two fingers scroll
// in wheel steps, and clickpad buttons (BTN_LEFT, BTN_RIGHT, ...) are pointer
// buttons. Other absolute devices (tablets, joysticks) are skipped until a
// pointer-acceleration and gesture layer lands. It runs on the server thread;
// the server polls the device fds on its Wayland event loop and calls
// ReadEvents() for the readable one.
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
    // (10 per wheel detent). The sign follows wl_pointer.axis: positive is
    // down or right, so a wheel rolled away from the user (REL_WHEEL +1) is a
    // negative vertical value.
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
  // Touchpads report at most this many multitouch slots. Slot state beyond
  // this is ignored.
  static constexpr int kMaxTouchSlots = 16;

  struct TouchSlot {
    bool active = false;
    int32_t x = 0;
    int32_t y = 0;
  };

  struct Device {
    int fd = -1;
    std::string name;
    // What this node is; one device can be both.
    bool keyboard = false;
    bool pointer = false;
    // A touchpad: absolute multitouch (or absolute X/Y) that this reader turns
    // into relative pointer motion and two-finger scroll. It counts as a
    // pointer (one-finger motion and clickpad buttons) but not a keyboard.
    bool touchpad = false;
    // True when the touchpad reports MT slots with tracking ids; otherwise
    // BTN_TOUCH and the absolute X/Y (or MT slot 0) position are used.
    bool has_mt = false;
    // True when the kernel also reports REL_WHEEL_HI_RES / REL_HWHEEL_HI_RES.
    // The low-resolution REL_WHEEL / REL_HWHEEL events then duplicate the
    // high-resolution ones and are skipped.
    bool hi_res_vertical = false;
    bool hi_res_horizontal = false;
    // Set when the node went away (ENODEV/ENXIO); the fd is closed then.
    bool disconnected = false;

    // Touchpad state. |current_slot| is the slot the next ABS_MT_* events
    // belong to. On each SYN_REPORT the active slots are averaged into a
    // centroid: one finger moves the pointer, two or more fingers scroll.
    int current_slot = 0;
    bool btn_touch = false;
    TouchSlot slots[kMaxTouchSlots];
    bool touch_state_valid = false;
    int last_touch_count = 0;
    double last_center_x = 0;
    double last_center_y = 0;
    double scroll_acc_x = 0;
    double scroll_acc_y = 0;
  };

  Device* FindDevice(int fd);
  void UpdateCapabilities();
  void ResetTouchState(Device* device);
  void ProcessTouchFrame(Device* device);
  void HandleTouchAbs(Device* device, uint32_t code, int32_t value);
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
