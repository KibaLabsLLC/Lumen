// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/wayland/lde_dmabuf.h"

#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <ios>
#include <vector>

#include "base/logging.h"
#include "ui/gfx/linux/dmabuf_uapi.h"

namespace kibaos {

namespace {

// DRM_FORMAT_ARGB8888 and DRM_FORMAT_XRGB8888 (fourcc 'AR24' and 'XR24').
constexpr uint32_t kDrmFormatArgb8888 = 0x34325241u;
constexpr uint32_t kDrmFormatXrgb8888 = 0x34325258u;

// DRM_FORMAT_MOD_LINEAR and DRM_FORMAT_MOD_INVALID.
constexpr uint64_t kDrmFormatModLinear = 0;
constexpr uint64_t kDrmFormatModInvalid = 0x00ffffffffffffffULL;

// The protocol's y_invert flag; interlaced buffers are not accepted.
constexpr uint32_t kFlagYInvert = 1;

// Largest single image accepted from a client, in bytes, so a bad size cannot
// make the server reserve all of memory.
constexpr uint64_t kMaxImageBytes = 256ull * 1024 * 1024;
constexpr int32_t kMaxDimension = 16384;

}  // namespace

LdeDmabuf::LdeDmabuf() = default;

LdeDmabuf::~LdeDmabuf() {
  Close();
}

bool LdeDmabuf::AddPlane(int fd,
                         uint32_t plane_index,
                         uint32_t offset,
                         uint32_t stride,
                         uint64_t modifier) {
  if (plane_index >= kMaxPlanes) {
    LOG(WARNING) << "linux-dmabuf: plane index " << plane_index
                 << " is out of range.";
    return false;
  }
  Plane& plane = planes_[plane_index];
  if (plane.present) {
    LOG(WARNING) << "linux-dmabuf: plane " << plane_index
                 << " was added more than once.";
    return false;
  }
  if (fd < 0) {
    LOG(WARNING) << "linux-dmabuf: plane " << plane_index
                 << " was added without a valid fd.";
    return false;
  }
  const int copy = fcntl(fd, F_DUPFD_CLOEXEC, 0);
  if (copy < 0) {
    PLOG(WARNING) << "linux-dmabuf: could not duplicate the plane fd.";
    return false;
  }
  plane.fd = copy;
  plane.offset = offset;
  plane.stride = stride;
  plane.modifier = modifier;
  plane.present = true;
  return true;
}

bool LdeDmabuf::Import(int32_t width,
                       int32_t height,
                       uint32_t format,
                       uint32_t flags) {
  imported_ = false;
  opaque_ = false;
  y_invert_ = false;

  if (width <= 0 || height <= 0 || width > kMaxDimension ||
      height > kMaxDimension) {
    LOG(WARNING) << "linux-dmabuf: invalid dimensions " << width << "x"
                 << height << ".";
    return false;
  }
  const uint64_t bytes = static_cast<uint64_t>(width) *
                         static_cast<uint64_t>(height) * 4;
  if (bytes > kMaxImageBytes) {
    LOG(WARNING) << "linux-dmabuf: image " << width << "x" << height
                 << " is too large for software composition.";
    return false;
  }

  if (format != kDrmFormatArgb8888 && format != kDrmFormatXrgb8888) {
    LOG(WARNING) << "linux-dmabuf: format 0x" << std::hex << format
                 << " is not supported; only ARGB8888 and XRGB8888 are.";
    return false;
  }
  if ((flags & ~kFlagYInvert) != 0) {
    LOG(WARNING) << "linux-dmabuf: flags 0x" << std::hex << flags
                 << " (interlaced) are not supported.";
    return false;
  }

  int plane_count = 0;
  for (const Plane& plane : planes_) {
    if (plane.present) {
      ++plane_count;
    }
  }
  if (!planes_[0].present || plane_count != 1) {
    LOG(WARNING) << "linux-dmabuf: expected one plane, got " << plane_count
                 << ".";
    return false;
  }

  const Plane& plane = planes_[0];
  if (plane.modifier != kDrmFormatModLinear &&
      plane.modifier != kDrmFormatModInvalid) {
    LOG(WARNING) << "linux-dmabuf: modifier 0x" << std::hex << plane.modifier
                 << " is not linear; software composition cannot read tiled "
                    "buffers.";
    return false;
  }
  if (plane.stride < static_cast<uint64_t>(width) * 4) {
    LOG(WARNING) << "linux-dmabuf: stride " << plane.stride
                 << " is smaller than one row of " << width << " pixels.";
    return false;
  }
  const uint64_t needed =
      static_cast<uint64_t>(plane.offset) +
      static_cast<uint64_t>(plane.stride) * static_cast<uint64_t>(height);
  if (needed > kMaxImageBytes) {
    LOG(WARNING) << "linux-dmabuf: plane size " << needed
                 << " is too large for software composition.";
    return false;
  }

  void* mapping = mmap(nullptr, static_cast<size_t>(needed), PROT_READ,
                       MAP_SHARED, plane.fd, 0);
  if (mapping == MAP_FAILED) {
    PLOG(WARNING) << "linux-dmabuf: cannot map the buffer for CPU reads"
                  << " (need a linear, memory-mappable dmabuf).";
    return false;
  }

  mapping_ = mapping;
  mapping_size_ = static_cast<size_t>(needed);
  mapped_fd_ = plane.fd;
  size_ = gfx::Size(width, height);
  format_ = format;
  opaque_ = format == kDrmFormatXrgb8888;
  y_invert_ = (flags & kFlagYInvert) != 0;
  imported_ = true;
  return true;
}

bool LdeDmabuf::CopyPixels(std::vector<uint8_t>* pixels) {
  if (!imported_ || !mapping_ || pixels == nullptr) {
    return false;
  }
  const int width = size_.width();
  const int height = size_.height();
  const size_t row_bytes = static_cast<size_t>(width) * 4;
  const size_t total = row_bytes * static_cast<size_t>(height);
  if (pixels->size() != total) {
    pixels->resize(total);
  }

  // Wait for any pending GPU writes to the dma-buf before reading it.
  dma_buf_sync sync = {};
  sync.flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ;
  if (ioctl(mapped_fd_, DMA_BUF_IOCTL_SYNC, &sync) != 0) {
    VLOG(1) << "linux-dmabuf: DMA_BUF_SYNC_START failed: "
            << std::strerror(errno);
  }

  const auto* base = static_cast<const uint8_t*>(mapping_);
  const auto* plane = base + planes_[0].offset;
  const size_t src_stride = planes_[0].stride;
  for (int y = 0; y < height; ++y) {
    const int src_y = y_invert_ ? height - 1 - y : y;
    uint8_t* dst_row = pixels->data() + static_cast<size_t>(y) * row_bytes;
    memcpy(dst_row, plane + static_cast<size_t>(src_y) * src_stride,
           row_bytes);
    if (opaque_) {
      // XRGB8888 has no alpha channel, so the copy is made fully opaque.
      for (int x = 0; x < width; ++x) {
        dst_row[static_cast<size_t>(x) * 4 + 3] = 0xFF;
      }
    }
  }

  sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
  if (ioctl(mapped_fd_, DMA_BUF_IOCTL_SYNC, &sync) != 0) {
    VLOG(1) << "linux-dmabuf: DMA_BUF_SYNC_END failed: "
            << std::strerror(errno);
  }
  return true;
}

void LdeDmabuf::Close() {
  if (mapping_) {
    munmap(mapping_, mapping_size_);
    mapping_ = nullptr;
  }
  mapping_size_ = 0;
  mapped_fd_ = -1;
  for (Plane& plane : planes_) {
    if (plane.fd >= 0) {
      close(plane.fd);
      plane.fd = -1;
    }
    plane.offset = 0;
    plane.stride = 0;
    plane.modifier = 0;
    plane.present = false;
  }
  size_ = gfx::Size();
  format_ = 0;
  opaque_ = false;
  y_invert_ = false;
  imported_ = false;
}

}  // namespace kibaos
