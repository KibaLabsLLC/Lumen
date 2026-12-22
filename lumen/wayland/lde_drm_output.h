// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_WAYLAND_LDE_DRM_OUTPUT_H_
#define LUMEN_WAYLAND_LDE_DRM_OUTPUT_H_

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/size.h"

namespace kibaos {

// The DRM/KMS outputs driven with dumb buffers, so LDE needs no Weston or other
// display server to put a desktop on the screens.
//
// The class opens one DRM device and drives every connected connector that has
// a usable mode and a free CRTC, so a multi-monitor desktop spans all attached
// displays. Each output gets its own CRTC, mode and two dumb buffers. While the
// kernel scans out one buffer, the server draws the next frame into the other.
// Outputs are laid out left to right in discovery order: the first starts at
// (0, 0), each later output at the right edge of the one before it. The DRM
// file descriptor is polled on the server's Wayland event loop for page-flip
// completion.
//
// All calls run on the thread that owns the server (the Wayland event loop
// thread). The output needs DRM master, which a bare TTY session has; a session
// with another compositor already owning the display fails to set the mode and
// logs why.
class LdeDrmOutput {
 public:
  // One display driven by this device. |origin| and |size| place it on the
  // desktop, in pixels.
  struct Output {
    uint32_t connector_id = 0;
    uint32_t crtc_id = 0;
    gfx::Size size;
    // Refresh rate in millihertz, from the mode. 60000 when the mode has no
    // refresh value.
    int32_t refresh_milli_hz = 60000;
    // Top-left corner of this output on the desktop layout.
    gfx::Point origin;
    // Name the server reports to clients, e.g. "LDE-1".
    std::string name;
    // DRM connector name, e.g. "HDMI-A-1", "eDP-1" or "DSI-1". This is the
    // name udev rules use in WL_OUTPUT to map a touchscreen to this output.
    std::string connector_name;
  };

  LdeDrmOutput();
  ~LdeDrmOutput();

  LdeDrmOutput(const LdeDrmOutput&) = delete;
  LdeDrmOutput& operator=(const LdeDrmOutput&) = delete;

  // Opens |requested_device|, or tries the first usable /dev/dri/card* when it
  // is empty, and sets a mode on every connected connector it can drive.
  // Returns false on failure and logs the reason.
  bool Start(const std::string& requested_device);
  void Stop();

  // The DRM device fd, or -1 when stopped. All outputs share this fd.
  int fd() const { return fd_; }
  const std::string& device_path() const { return device_path_; }
  size_t output_count() const { return states_.size(); }
  const Output& output(size_t index) const { return states_[index].info; }

  // The buffer the next Present(index) scans out. The previous flip of that
  // output has completed, so this is the buffer that is not on screen now. Its
  // layout is XRGB8888 (B, G, R, X bytes on a little-endian machine) with row
  // stride |stride(index)|.
  uint8_t* draw_buffer(size_t index) {
    return states_[index].buffers[states_[index].draw_index].pixels;
  }
  int stride(size_t index) const {
    return static_cast<int>(states_[index].buffers[states_[index].draw_index].stride);
  }

  // Queues a page flip of output |index| to the buffer written through
  // draw_buffer(index). Returns false when a previous flip of that output is
  // still pending, when |index| is invalid or the kernel refused the flip. On
  // failure |flip_pending| stays false, so the caller can retry.
  bool Present(size_t index);
  bool flip_pending(size_t index) const {
    return index < states_.size() && states_[index].flip_pending;
  }

  // Handles the DRM events that are ready on fd(): a page-flip completion makes
  // the flipped buffer the front buffer of its output and the other one the
  // next draw buffer. Returns a bitmask of the outputs whose pending flip
  // completed during this call (bit i = output i).
  uint32_t HandleEvents();

 private:
  struct Buffer {
    uint32_t handle = 0;
    uint32_t fb_id = 0;
    uint32_t stride = 0;
    size_t size = 0;
    uint8_t* pixels = nullptr;
  };

  struct State {
    Output info;
    Buffer buffers[2];
    int front_index = 0;
    int draw_index = 1;
    int pending_index = 1;
    bool flip_pending = false;
    // Set by the page-flip handler during HandleEvents().
    bool flip_completed = false;
    // A failed flip is retried by the server; log only the first failure so a
    // persistent error does not fill the log.
    bool flip_failure_logged = false;
  };

  // Works on a candidate card while probing. On success the started outputs
  // are moved into |this|; on failure everything already set is cleaned up.
  bool TryDevice(int fd, const std::string& path);
  bool CreateBuffer(int fd, uint32_t width, uint32_t height, Buffer* buffer);
  void DestroyBuffer(int fd, Buffer* buffer);

  static void OnPageFlipEvent(int fd,
                              unsigned int sequence,
                              unsigned int tv_sec,
                              unsigned int tv_usec,
                              void* user_data);

  int fd_ = -1;
  std::string device_path_;
  bool master_ = false;
  std::vector<State> states_;
};

}  // namespace kibaos

#endif  // LUMEN_WAYLAND_LDE_DRM_OUTPUT_H_
