// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_WAYLAND_LDE_DRM_OUTPUT_H_
#define LUMEN_WAYLAND_LDE_DRM_OUTPUT_H_

#include <stdint.h>

#include <string>

#include "ui/gfx/geometry/size.h"

namespace kibaos {

// One DRM/KMS output driven with dumb buffers, so LDE needs no Weston or other
// display server to put a desktop on a screen.
//
// The output opens a DRM device, picks the first connected connector and its
// preferred mode, and scans out an XRGB8888 frame that the server composes in
// software. Two dumb buffers alternate: while the kernel scans out one, the
// server draws the next frame into the other. The DRM file descriptor is
// polled on the server's Wayland event loop for page-flip completion.
//
// All calls run on the thread that owns the server (the Wayland event loop
// thread). The output needs DRM master, which a bare TTY session has; a session
// with another compositor already owning the display fails to set the mode and
// logs why.
class LdeDrmOutput {
 public:
  LdeDrmOutput();
  ~LdeDrmOutput();

  LdeDrmOutput(const LdeDrmOutput&) = delete;
  LdeDrmOutput& operator=(const LdeDrmOutput&) = delete;

  // Opens |requested_device|, or the first usable /dev/dri/card* when it is
  // empty, picks an output and sets its mode. Returns false on failure and logs
  // the reason.
  bool Start(const std::string& requested_device);
  void Stop();

  // The DRM device fd, or -1 when stopped.
  int fd() const { return fd_; }
  const std::string& device_path() const { return device_path_; }
  const gfx::Size& size() const { return size_; }
  // Refresh rate in millihertz, from the mode. 60000 when the mode has no
  // refresh value.
  int32_t refresh_milli_hz() const { return refresh_milli_hz_; }

  // The buffer the next Present() scans out. The previous flip has completed,
  // so this is the buffer that is not on screen now. Its layout is XRGB8888
  // (B, G, R, X bytes on a little-endian machine) with row stride |stride()|.
  uint8_t* draw_buffer() { return buffers_[draw_index_].pixels; }
  int stride() const { return static_cast<int>(buffers_[draw_index_].stride); }

  // Queues a page flip to the buffer written through draw_buffer(). Returns
  // false when a previous flip is still pending or the kernel refused the
  // flip. On failure |flip_pending| stays false, so the caller can retry.
  bool Present();
  bool flip_pending() const { return flip_pending_; }

  // Handles the DRM events that are ready on fd(): a page-flip completion makes
  // the flipped buffer the front buffer and the other one the next draw buffer.
  void HandleEvents();

 private:
  struct Buffer {
    uint32_t handle = 0;
    uint32_t fb_id = 0;
    uint32_t stride = 0;
    size_t size = 0;
    uint8_t* pixels = nullptr;
  };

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
  uint32_t crtc_id_ = 0;
  uint32_t connector_id_ = 0;
  gfx::Size size_;
  int32_t refresh_milli_hz_ = 60000;
  Buffer buffers_[2];
  int front_index_ = 0;
  int draw_index_ = 1;
  int pending_index_ = 1;
  bool flip_pending_ = false;
  // A failed flip is retried by the server; log only the first failure so a
  // persistent error does not fill the log.
  bool flip_failure_logged_ = false;
};

}  // namespace kibaos

#endif  // LUMEN_WAYLAND_LDE_DRM_OUTPUT_H_
