// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_WAYLAND_LDE_DMABUF_H_
#define LUMEN_WAYLAND_LDE_DMABUF_H_

#include <stddef.h>
#include <stdint.h>

#include <vector>

#include "ui/gfx/geometry/size.h"

namespace kibaos {

// One imported dma-buf image from a Wayland client (zwp_linux_buffer_params_v1).
//
// LDE composes in software into a dumb buffer, so it reads the client's pixels
// on the CPU. Only single-plane, linear ARGB8888 and XRGB8888 buffers are
// accepted, and only when the dma-buf can be memory-mapped. The image owns the
// dma-buf file descriptor copies it was given; Close() or the destructor closes
// them and drops the mapping.
class LdeDmabuf {
 public:
  LdeDmabuf();
  ~LdeDmabuf();

  LdeDmabuf(const LdeDmabuf&) = delete;
  LdeDmabuf& operator=(const LdeDmabuf&) = delete;

  // Number of planes a params object can hold.
  static constexpr uint32_t kMaxPlanes = 4;

  // Adds one plane. The fd is duplicated, so the caller keeps its own. Returns
  // false when |plane_index| is too large, the plane is already set, or the
  // duplicate fails.
  bool AddPlane(int fd,
                uint32_t plane_index,
                uint32_t offset,
                uint32_t stride,
                uint64_t modifier);

  // Checks the format, modifier, dimensions and planes, then maps the first
  // plane for CPU reads. Returns false and logs why when the buffer cannot be
  // read by this server; on failure every duplicated plane fd is closed and
  // the object holds no planes, so a later Import() needs AddPlane() again.
  // Calling Import() on an already imported image returns false; Close()
  // first to reuse the object.
  bool Import(int32_t width, int32_t height, uint32_t format, uint32_t flags);
  bool is_imported() const { return imported_; }

  const gfx::Size& size() const { return size_; }
  // True for XRGB8888, whose pixels have no alpha channel.
  bool opaque() const { return opaque_; }

  // Copies the image into |pixels| as BGRA32 rows (B, G, R, A bytes on a
  // little-endian machine), top-down and tightly packed, premultiplied as
  // Wayland defines them. Returns false when the buffer was not imported.
  bool CopyPixels(std::vector<uint8_t>* pixels);

  // Drops the mapping and closes every plane fd.
  void Close();

 private:
  struct Plane {
    int fd = -1;
    uint32_t offset = 0;
    uint32_t stride = 0;
    uint64_t modifier = 0;
    bool present = false;
  };

  Plane planes_[kMaxPlanes];
  void* mapping_ = nullptr;
  size_t mapping_size_ = 0;
  int mapped_fd_ = -1;
  gfx::Size size_;
  uint32_t format_ = 0;
  bool opaque_ = false;
  bool y_invert_ = false;
  bool imported_ = false;
};

}  // namespace kibaos

#endif  // LUMEN_WAYLAND_LDE_DMABUF_H_
