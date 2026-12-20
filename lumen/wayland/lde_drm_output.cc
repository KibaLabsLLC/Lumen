// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/wayland/lde_drm_output.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include <cerrno>
#include <cstring>
#include <string>

#include "base/logging.h"

namespace kibaos {

namespace {

// Names of the card nodes tried when no device is given on the command line.
constexpr int kMaxDrmCards = 10;

bool IsUsableMode(const drmModeModeInfo& mode) {
  return mode.hdisplay > 0 && mode.vdisplay > 0;
}

}  // namespace

LdeDrmOutput::LdeDrmOutput() = default;

LdeDrmOutput::~LdeDrmOutput() {
  Stop();
}

bool LdeDrmOutput::Start(const std::string& requested_device) {
  Stop();

  std::string path;
  if (!requested_device.empty()) {
    path = requested_device;
  } else {
    for (int card = 0; card < kMaxDrmCards; ++card) {
      const std::string candidate = "/dev/dri/card" + std::to_string(card);
      int fd = open(candidate.c_str(), O_RDWR | O_CLOEXEC);
      if (fd < 0) {
        continue;
      }
      if (TryDevice(fd, candidate)) {
        return true;
      }
      close(fd);
    }
    LOG(ERROR) << "No usable DRM/KMS device found under /dev/dri/card*. "
                  "Check that the session can open /dev/dri/card* (root or "
                  "the video group).";
    return false;
  }

  int fd = open(path.c_str(), O_RDWR | O_CLOEXEC);
  if (fd < 0) {
    PLOG(ERROR) << "Cannot open DRM device " << path;
    return false;
  }
  if (!TryDevice(fd, path)) {
    close(fd);
    LOG(ERROR) << "DRM device " << path
               << " has no connected output that can be modeset.";
    return false;
  }
  return true;
}

bool LdeDrmOutput::TryDevice(int fd, const std::string& path) {
  drmModeRes* resources = drmModeGetResources(fd);
  if (!resources) {
    VLOG(1) << path << " is not a modesetting DRM device.";
    return false;
  }
  if (resources->count_connectors == 0 || resources->count_crtcs == 0) {
    drmModeFreeResources(resources);
    return false;
  }

  bool started = false;
  for (int c = 0; c < resources->count_connectors && !started; ++c) {
    drmModeConnector* connector =
        drmModeGetConnector(fd, resources->connectors[c]);
    if (!connector) {
      continue;
    }
    if (connector->connection != DRM_MODE_CONNECTED ||
        connector->count_modes == 0) {
      drmModeFreeConnector(connector);
      continue;
    }

    // The CRTC the connector was last driven by, or the first CRTC when the
    // connector has no current encoder (a fresh boot).
    uint32_t crtc_id = 0;
    if (connector->encoder_id != 0) {
      drmModeEncoder* encoder = drmModeGetEncoder(fd, connector->encoder_id);
      if (encoder) {
        crtc_id = encoder->crtc_id;
        drmModeFreeEncoder(encoder);
      }
    }
    if (crtc_id == 0) {
      for (int i = 0; i < resources->count_encoders; ++i) {
        drmModeEncoder* encoder = drmModeGetEncoder(fd, resources->encoders[i]);
        if (!encoder) {
          continue;
        }
        if (encoder->crtc_id != 0) {
          crtc_id = encoder->crtc_id;
          drmModeFreeEncoder(encoder);
          break;
        }
        drmModeFreeEncoder(encoder);
      }
    }
    if (crtc_id == 0) {
      crtc_id = resources->crtcs[0];
    }

    drmModeModeInfo* chosen = nullptr;
    for (int m = 0; m < connector->count_modes; ++m) {
      if (!IsUsableMode(connector->modes[m])) {
        continue;
      }
      if ((connector->modes[m].type & DRM_MODE_TYPE_PREFERRED) != 0) {
        chosen = &connector->modes[m];
        break;
      }
      if (!chosen) {
        chosen = &connector->modes[m];
      }
    }
    if (!chosen) {
      drmModeFreeConnector(connector);
      continue;
    }

    if (drmSetMaster(fd) != 0) {
      PLOG(ERROR) << "Could not become DRM master on " << path
                  << " (another compositor may own the display)";
      drmModeFreeConnector(connector);
      continue;
    }

    const gfx::Size size(chosen->hdisplay, chosen->vdisplay);
    bool ok = CreateBuffer(fd, static_cast<uint32_t>(size.width()),
                           static_cast<uint32_t>(size.height()), &buffers_[0]);
    if (ok) {
      ok = CreateBuffer(fd, static_cast<uint32_t>(size.width()),
                        static_cast<uint32_t>(size.height()), &buffers_[1]);
    }
    if (ok && drmModeSetCrtc(fd, crtc_id, buffers_[0].fb_id, 0, 0,
                             &connector->connector_id, 1, chosen) != 0) {
      PLOG(ERROR) << "drmModeSetCrtc failed on " << path;
      ok = false;
    }
    if (ok) {
      fd_ = fd;
      device_path_ = path;
      crtc_id_ = crtc_id;
      connector_id_ = connector->connector_id;
      size_ = size;
      refresh_milli_hz_ =
          chosen->vrefresh > 0 ? chosen->vrefresh * 1000 : 60000;
      front_index_ = 0;
      draw_index_ = 1;
      pending_index_ = 1;
      flip_pending_ = false;
      LOG(INFO) << "DRM/KMS output " << path << " CRTC " << crtc_id_
                << " connector " << connector_id_ << ": " << size_.width()
                << "x" << size_.height() << " at " << refresh_milli_hz_
                << " mHz.";
      started = true;
    } else {
      DestroyBuffer(fd, &buffers_[0]);
      DestroyBuffer(fd, &buffers_[1]);
      drmDropMaster(fd);
    }
    drmModeFreeConnector(connector);
  }
  drmModeFreeResources(resources);
  return started;
}

bool LdeDrmOutput::CreateBuffer(int fd,
                                uint32_t width,
                                uint32_t height,
                                Buffer* buffer) {
  struct drm_mode_create_dumb create = {};
  create.width = width;
  create.height = height;
  create.bpp = 32;
  if (drmIoctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &create) != 0) {
    PLOG(ERROR) << "DRM_IOCTL_MODE_CREATE_DUMB failed";
    return false;
  }

  buffer->handle = create.handle;
  buffer->stride = create.pitch;
  buffer->size = static_cast<size_t>(create.size);

  if (drmModeAddFB(fd, width, height, /*depth=*/24, /*bpp=*/32, create.pitch,
                   create.handle, &buffer->fb_id) != 0) {
    PLOG(ERROR) << "drmModeAddFB failed";
    struct drm_mode_destroy_dumb destroy = {};
    destroy.handle = create.handle;
    drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &destroy);
    buffer->handle = 0;
    return false;
  }

  struct drm_mode_map_dumb map = {};
  map.handle = create.handle;
  if (drmIoctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &map) != 0) {
    PLOG(ERROR) << "DRM_IOCTL_MODE_MAP_DUMB failed";
    DestroyBuffer(fd, buffer);
    return false;
  }

  void* pixels = mmap(nullptr, buffer->size, PROT_READ | PROT_WRITE, MAP_SHARED,
                      fd, static_cast<off_t>(map.offset));
  if (pixels == MAP_FAILED) {
    PLOG(ERROR) << "mmap of the dumb buffer failed";
    DestroyBuffer(fd, buffer);
    return false;
  }
  buffer->pixels = static_cast<uint8_t*>(pixels);
  memset(buffer->pixels, 0, buffer->size);
  return true;
}

void LdeDrmOutput::DestroyBuffer(int fd, Buffer* buffer) {
  if (buffer->pixels) {
    munmap(buffer->pixels, buffer->size);
    buffer->pixels = nullptr;
  }
  if (buffer->fb_id != 0) {
    drmModeRmFB(fd, buffer->fb_id);
    buffer->fb_id = 0;
  }
  if (buffer->handle != 0) {
    struct drm_mode_destroy_dumb destroy = {};
    destroy.handle = buffer->handle;
    drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &destroy);
    buffer->handle = 0;
  }
  buffer->stride = 0;
  buffer->size = 0;
}

void LdeDrmOutput::Stop() {
  if (fd_ < 0) {
    return;
  }
  // Turn the output off and release DRM master before closing, so the console
  // gets the display back.
  drmModeSetCrtc(fd_, crtc_id_, 0, 0, 0, nullptr, 0, nullptr);
  DestroyBuffer(fd_, &buffers_[0]);
  DestroyBuffer(fd_, &buffers_[1]);
  drmDropMaster(fd_);
  close(fd_);
  fd_ = -1;
  device_path_.clear();
  crtc_id_ = 0;
  connector_id_ = 0;
  size_ = gfx::Size();
  flip_pending_ = false;
  front_index_ = 0;
  draw_index_ = 1;
  pending_index_ = 1;
}

bool LdeDrmOutput::Present() {
  if (fd_ < 0 || flip_pending_) {
    return false;
  }
  const uint32_t fb_id = buffers_[draw_index_].fb_id;
  if (drmModePageFlip(fd_, crtc_id_, fb_id, DRM_MODE_PAGE_FLIP_EVENT, this) !=
      0) {
    PLOG(ERROR) << "drmModePageFlip failed";
    return false;
  }
  pending_index_ = draw_index_;
  flip_pending_ = true;
  return true;
}

void LdeDrmOutput::HandleEvents() {
  if (fd_ < 0) {
    return;
  }
  drmEventContext context = {};
  context.version = DRM_EVENT_CONTEXT_VERSION;
  context.page_flip_handler = &LdeDrmOutput::OnPageFlipEvent;
  drmHandleEvent(fd_, &context);
}

// static
void LdeDrmOutput::OnPageFlipEvent(int fd,
                                   unsigned int sequence,
                                   unsigned int tv_sec,
                                   unsigned int tv_usec,
                                   void* user_data) {
  auto* output = static_cast<LdeDrmOutput*>(user_data);
  if (!output) {
    return;
  }
  output->flip_pending_ = false;
  output->front_index_ = output->pending_index_;
  output->draw_index_ = 1 - output->front_index_;
}

}  // namespace kibaos
