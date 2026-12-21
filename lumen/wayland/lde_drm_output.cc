// Copyright 2025 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/wayland/lde_drm_output.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <string>
#include <vector>

#include "base/logging.h"

namespace kibaos {

namespace {

// Names of the card nodes tried when no device is given on the command line.
constexpr int kMaxDrmCards = 10;

bool IsUsableMode(const drmModeModeInfo& mode) {
  return mode.hdisplay > 0 && mode.vdisplay > 0;
}

// Finds the index of |crtc_id| in resources->crtcs, or false when it is not a
// CRTC of this device.
bool FindCrtcIndex(const drmModeRes* resources,
                   uint32_t crtc_id,
                   int* index) {
  for (int i = 0; i < resources->count_crtcs; ++i) {
    if (resources->crtcs[i] == crtc_id) {
      *index = i;
      return true;
    }
  }
  return false;
}

// CRTCs that other connected connectors already drive, so a fresh modeset does
// not take the CRTC of a second display away from it.
std::vector<uint32_t> CrtcsUsedByOtherConnectors(
    int fd,
    const drmModeRes* resources,
    uint32_t connector_id) {
  std::vector<uint32_t> used;
  for (int c = 0; c < resources->count_connectors; ++c) {
    if (resources->connectors[c] == connector_id) {
      continue;
    }
    drmModeConnector* other =
        drmModeGetConnector(fd, resources->connectors[c]);
    if (!other) {
      continue;
    }
    if (other->connection == DRM_MODE_CONNECTED &&
        other->encoder_id != 0) {
      drmModeEncoder* encoder = drmModeGetEncoder(fd, other->encoder_id);
      if (encoder) {
        if (encoder->crtc_id != 0) {
          used.push_back(encoder->crtc_id);
        }
        drmModeFreeEncoder(encoder);
      }
    }
    drmModeFreeConnector(other);
  }
  return used;
}

// Picks a CRTC the connector can actually be driven by: the connector's
// current CRTC when it is usable and free, else the first CRTC the connector's
// encoder allows that no other connected connector uses (on a fresh boot, the
// union of all encoders' masks). Returns 0 when there is none.
uint32_t ChooseCrtc(int fd,
                    const drmModeRes* resources,
                    const drmModeConnector* connector,
                    const std::vector<uint32_t>& used) {
  // A CRTC is usable by this encoder only when its index bit is set in
  // possible_crtcs. Without a current encoder (a fresh boot) libdrm does not
  // say which encoder belongs to the connector, so any free CRTC is allowed.
  bool mask_valid = false;
  uint64_t allowed_mask = 0;
  uint32_t current_crtc = 0;
  if (connector->encoder_id != 0) {
    drmModeEncoder* encoder = drmModeGetEncoder(fd, connector->encoder_id);
    if (encoder) {
      current_crtc = encoder->crtc_id;
      if (encoder->possible_crtcs != 0 && resources->count_crtcs > 0 &&
          resources->count_crtcs <= 32) {
        allowed_mask = encoder->possible_crtcs;
        mask_valid = true;
      }
      drmModeFreeEncoder(encoder);
    }
  }
  if (!mask_valid) {
    // Fresh boot: the connector has no current encoder, so libdrm does not say
    // which encoder belongs to it. Use the CRTCs any encoder can drive.
    for (int e = 0; e < resources->count_encoders; ++e) {
      drmModeEncoder* encoder = drmModeGetEncoder(fd, resources->encoders[e]);
      if (!encoder) {
        continue;
      }
      allowed_mask |= encoder->possible_crtcs;
      drmModeFreeEncoder(encoder);
    }
    if (allowed_mask != 0 && resources->count_crtcs > 0 &&
        resources->count_crtcs <= 32) {
      mask_valid = true;
    }
  }

  if (current_crtc != 0) {
    int index = -1;
    if (FindCrtcIndex(resources, current_crtc, &index) &&
        (!mask_valid || (allowed_mask & (1ull << index)) != 0) &&
        std::find(used.begin(), used.end(), current_crtc) == used.end()) {
      return current_crtc;
    }
  }

  for (int i = 0; i < resources->count_crtcs; ++i) {
    if (mask_valid && (allowed_mask & (1ull << i)) == 0) {
      continue;
    }
    const uint32_t crtc = resources->crtcs[i];
    if (std::find(used.begin(), used.end(), crtc) != used.end()) {
      continue;
    }
    return crtc;
  }
  return 0;
}

int32_t RefreshMilliHzForMode(const drmModeModeInfo& mode) {
  int32_t hz = mode.vrefresh;
  if (hz <= 0 && mode.clock > 0 && mode.htotal > 0 && mode.vtotal > 0) {
    // clock is in kHz; one frame is htotal * vtotal pixel clocks.
    const int64_t lines =
        static_cast<int64_t>(mode.htotal) * mode.vtotal;
    hz = static_cast<int32_t>((static_cast<int64_t>(mode.clock) * 1000 +
                               lines / 2) /
                              lines);
  }
  return hz > 0 ? hz * 1000 : 60000;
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

    const std::vector<uint32_t> used =
        CrtcsUsedByOtherConnectors(fd, resources, connector->connector_id);
    const uint32_t crtc_id =
        ChooseCrtc(fd, resources, connector, used);
    if (crtc_id == 0) {
      LOG(WARNING) << "No free CRTC for connector "
                   << connector->connector_id << " on " << path << ".";
      drmModeFreeConnector(connector);
      continue;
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
      refresh_milli_hz_ = RefreshMilliHzForMode(*chosen);
      front_index_ = 0;
      draw_index_ = 1;
      pending_index_ = 1;
      flip_pending_ = false;
      flip_failure_logged_ = false;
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

  if (create.pitch < width * 4 ||
      buffer->size < static_cast<size_t>(create.pitch) * height) {
    LOG(ERROR) << "Dumb buffer is smaller than its " << width << "x" << height
               << " frame.";
    DestroyBuffer(fd, buffer);
    return false;
  }

  if (drmModeAddFB(fd, width, height, /*depth=*/24, /*bpp=*/32, create.pitch,
                   create.handle, &buffer->fb_id) != 0) {
    PLOG(ERROR) << "drmModeAddFB failed";
    struct drm_mode_destroy_dumb destroy = {};
    destroy.handle = create.handle;
    drmIoctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &destroy);
    buffer->handle = 0;
    buffer->stride = 0;
    buffer->size = 0;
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
  if (drmModeSetCrtc(fd_, crtc_id_, 0, 0, 0, nullptr, 0, nullptr) != 0) {
    VLOG(1) << "Could not turn off CRTC " << crtc_id_ << " on " << device_path_
            << ".";
  }
  DestroyBuffer(fd_, &buffers_[0]);
  DestroyBuffer(fd_, &buffers_[1]);
  drmDropMaster(fd_);
  close(fd_);
  fd_ = -1;
  device_path_.clear();
  crtc_id_ = 0;
  connector_id_ = 0;
  size_ = gfx::Size();
  refresh_milli_hz_ = 60000;
  flip_pending_ = false;
  flip_failure_logged_ = false;
  front_index_ = 0;
  draw_index_ = 1;
  pending_index_ = 1;
}

bool LdeDrmOutput::Present() {
  if (fd_ < 0 || flip_pending_) {
    return false;
  }
  const uint32_t fb_id = buffers_[draw_index_].fb_id;
  if (fb_id == 0) {
    return false;
  }
  if (drmModePageFlip(fd_, crtc_id_, fb_id, DRM_MODE_PAGE_FLIP_EVENT, this) !=
      0) {
    if (!flip_failure_logged_) {
      PLOG(ERROR) << "drmModePageFlip failed";
      flip_failure_logged_ = true;
    }
    return false;
  }
  flip_failure_logged_ = false;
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
  const int ret = drmHandleEvent(fd_, &context);
  if (ret != 0 && errno != EAGAIN && errno != EINTR) {
    VLOG(1) << "drmHandleEvent failed on " << device_path_ << ": "
            << std::strerror(errno);
  }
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
