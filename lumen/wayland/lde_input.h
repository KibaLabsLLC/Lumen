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
// The reader is deliberately small: keyboards, relative pointers (mice),
// absolute pointers (VM tablets and drawing tablets) and touchpads and
// touchscreens. An absolute pointer reports ABS_X/ABS_Y without touchpad or
// touchscreen markers; its normalized position goes to on_pointer_absolute so
// the pointer follows a tablet or a virtual machine's absolute mouse. A
// touchpad is read from its evdev absolute
// multitouch events: one finger moves the pointer one-to-one in device units,
// two fingers scroll in wheel steps, and clickpad buttons (BTN_LEFT,
// BTN_RIGHT, ...) are pointer buttons. A device with absolute or multitouch
// axes and no touchpad markers (INPUT_PROP_DIRECT, or no INPUT_PROP_POINTER /
// INPUT_PROP_BUTTONPAD and no touchpad tool keys) is a touchscreen: its active
// contacts are forwarded as touch events in normalized device coordinates.
// Each touchscreen carries the output name from its udev WL_OUTPUT property
// (empty when unset), so the server can map it to an output. Other absolute
// devices (tablets, joysticks) keep the old fallback until a
// pointer-acceleration and gesture layer lands. It runs on the server thread;
// the server polls the device fds on its Wayland event loop and calls
// ReadEvents() for the readable one.
class LdeInput {
 public:
  // One touchscreen device, for the server's device-to-output mapping.
  struct TouchscreenInfo {
    // Stable device index passed to the touch callbacks.
    int device = -1;
    // evdev device name (EVIOCGNAME), or the event node when unnamed.
    std::string name;
    // Output name from the udev WL_OUTPUT property, e.g. "HDMI-A-1". Empty
    // when the property is not set or the udev database is not readable.
    std::string output_name;
  };
  // Wayland's wl_pointer.axis values. The server casts these to wl_pointer axis
  // numbers when it sends the event.
  static constexpr uint32_t kAxisVertical = 0;
  static constexpr uint32_t kAxisHorizontal = 1;

  struct Callbacks {
    // One SYN_REPORT worth of relative motion, in pixels.
    base::RepeatingCallback<void(double dx, double dy)> on_pointer_motion;
    // Absolute pointer position, normalized to [0, 1] on the device's active
    // area, with (0, 0) at its top-left. Sent for absolute pointers such as a
    // VM tablet instead of on_pointer_motion.
    base::RepeatingCallback<void(double x, double y)> on_pointer_absolute;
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
    // Touchscreen contacts. |device| is the TouchscreenInfo::device index of
    // the touchscreen; |id| is the kernel tracking id (0 for a single-touch
    // device); |x| and |y| are normalized to [0, 1] on the device's active
    // area, with (0, 0) at its top-left. Contacts are reported between down
    // and up, and frame runs once after each SYN_REPORT that changed a
    // contact. cancel abandons every active contact of |device| and is
    // followed by no more motion or up events for them.
    base::RepeatingCallback<void(int device, int32_t id, double x, double y)>
        on_touch_down;
    base::RepeatingCallback<void(int device, int32_t id, double x, double y)>
        on_touch_motion;
    base::RepeatingCallback<void(int device, int32_t id)> on_touch_up;
    base::RepeatingCallback<void()> on_touch_frame;
    base::RepeatingCallback<void(int device)> on_touch_cancel;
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
  bool has_touch() const { return has_touch_; }
  const std::vector<int>& fds() const { return fds_; }
  size_t device_count() const { return devices_.size(); }
  const std::vector<TouchscreenInfo>& touchscreens() const {
    return touchscreens_;
  }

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
    // Touchscreen contact state. |tracking_id| is the kernel ABS_MT_TRACKING_ID
    // (0 for single-touch); |reported| and |reported_id| say what the last
    // SYN_REPORT forwarded, so a lift or a reused slot sends the matching up.
    int32_t tracking_id = -1;
    bool reported = false;
    int32_t reported_id = -1;
    int32_t reported_x = 0;
    int32_t reported_y = 0;
  };

  struct Device {
    int fd = -1;
    // Index in devices_, stable for the lifetime of the started input.
    int index = -1;
    std::string name;
    // Output name from the udev WL_OUTPUT property for touchscreens.
    std::string output_name;
    // What this node is; one device can be both.
    bool keyboard = false;
    bool pointer = false;
    // A touchpad: absolute multitouch (or absolute X/Y) that this reader turns
    // into relative pointer motion and two-finger scroll. It counts as a
    // pointer (one-finger motion and clickpad buttons) but not a keyboard.
    bool touchpad = false;
    // A touchscreen: absolute or multitouch axes without touchpad markers. Its
    // contacts go to on_touch_* and it does not count as a relative pointer.
    bool touchscreen = false;
    // An absolute pointer: ABS_X/ABS_Y with no touch markers (a VM tablet or
    // a drawing tablet without a screen). It counts as a pointer and sends
    // normalized positions to on_pointer_absolute.
    bool absolute_pointer = false;
    // Last ABS_X/ABS_Y value of an absolute pointer and the state needed to
    // report it once per SYN_REPORT.
    int32_t abs_pointer_x = 0;
    int32_t abs_pointer_y = 0;
    bool has_abs_pointer_x = false;
    bool has_abs_pointer_y = false;
    bool abs_pointer_dirty = false;
    // Active-area range of the touchscreen's primary X and Y axes. Values are
    // normalized to [0, 1] with these bounds before they leave the reader.
    int32_t abs_min_x = 0;
    int32_t abs_max_x = 1;
    int32_t abs_min_y = 0;
    int32_t abs_max_y = 1;
    // True when the device (touchpad or touchscreen) reports MT slots with
    // tracking ids; otherwise BTN_TOUCH and the absolute X/Y (or MT slot 0)
    // position are used.
    bool has_mt = false;
    // A protocol-A touchscreen reports ABS_MT_POSITION_X/Y without tracking
    // ids; contacts are delimited by SYN_MT_REPORT inside one SYN_REPORT.
    bool mt_protocol_a = false;
    int32_t mt_pending_x = 0;
    int32_t mt_pending_y = 0;
    bool mt_has_pending = false;
    int mt_report_count = 0;
    // True when the kernel also reports REL_WHEEL_HI_RES / REL_HWHEEL_HI_RES.
    // The low-resolution REL_WHEEL / REL_HWHEEL events then duplicate the
    // high-resolution ones and are skipped.
    bool hi_res_vertical = false;
    bool hi_res_horizontal = false;
    // Set when the node went away (ENODEV/ENXIO); the fd is closed then.
    bool disconnected = false;

    // Touch state. |current_slot| is the slot the next ABS_MT_* events belong
    // to. For a touchpad, each SYN_REPORT averages the active slots into a
    // centroid: one finger moves the pointer, two or more fingers scroll. For
    // a touchscreen, each slot is one contact and changes are forwarded on
    // SYN_REPORT.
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
  void CancelTouch(Device* device);
  void ProcessTouchFrame(Device* device);
  void ProcessTouchscreenFrame(Device* device);
  void HandleTouchAbs(Device* device, uint32_t code, int32_t value);
  void ProcessMtReport(Device* device);
  double NormalizeTouchX(const Device& device, int32_t value) const;
  double NormalizeTouchY(const Device& device, int32_t value) const;
  void FlushPointerMotion();
  void FlushAbsolutePointer(Device* device);

  Callbacks callbacks_;
  std::vector<Device> devices_;
  std::vector<TouchscreenInfo> touchscreens_;
  std::vector<int> fds_;
  bool has_keyboard_ = false;
  bool has_pointer_ = false;
  bool has_touch_ = false;
  double pending_dx_ = 0;
  double pending_dy_ = 0;
};

}  // namespace kibaos

#endif  // LUMEN_WAYLAND_LDE_INPUT_H_
