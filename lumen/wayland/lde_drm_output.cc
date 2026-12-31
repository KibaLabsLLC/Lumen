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
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "base/logging.h"

namespace kibaos {

namespace {

// Names of the card nodes tried when no device is given on the command line.
constexpr int kMaxDrmCards = 10;

// HandleEvents() reports completed flips in a uint32_t mask, so at most this
// many outputs can be driven.
constexpr size_t kMaxOutputs = 32;

// Upper bound for a mode width or height. A real panel is far below this; a
// bogus mode from a virtual or broken connector is skipped instead of asking
// for a huge dumb buffer. 16384 keeps |width * 4| and |stride * height| in the
// 32-bit range of the DRM structures.
constexpr uint32_t kMaxModeDimension = 16384;

bool IsUsableMode(const drmModeModeInfo& mode) {
  return mode.hdisplay > 0 && mode.vdisplay > 0 &&
         mode.hdisplay <= kMaxModeDimension &&
         mode.vdisplay <= kMaxModeDimension;
}

// DRM connector type prefix used by the kernel connector names (e.g. HDMI-A-1,
// eDP-1, DP-2). Matches the names udev rules put in WL_OUTPUT.
const char* ConnectorTypeName(uint32_t connector_type) {
  switch (connector_type) {
    case DRM_MODE_CONNECTOR_VGA:
      return "VGA";
    case DRM_MODE_CONNECTOR_DVII:
      return "DVI-I";
    case DRM_MODE_CONNECTOR_DVID:
      return "DVI-D";
    case DRM_MODE_CONNECTOR_DVIA:
      return "DVI-A";
    case DRM_MODE_CONNECTOR_Composite:
      return "Composite";
    case DRM_MODE_CONNECTOR_SVIDEO:
      return "SVIDEO";
    case DRM_MODE_CONNECTOR_LVDS:
      return "LVDS";
    case DRM_MODE_CONNECTOR_Component:
      return "Component";
    case DRM_MODE_CONNECTOR_9PinDIN:
      return "9PinDIN";
    case DRM_MODE_CONNECTOR_DisplayPort:
      return "DP";
    case DRM_MODE_CONNECTOR_HDMIA:
      return "HDMI-A";
    case DRM_MODE_CONNECTOR_HDMIB:
      return "HDMI-B";
    case DRM_MODE_CONNECTOR_TV:
      return "TV";
    case DRM_MODE_CONNECTOR_eDP:
      return "eDP";
    case DRM_MODE_CONNECTOR_VIRTUAL:
      return "Virtual";
    case DRM_MODE_CONNECTOR_DSI:
      return "DSI";
    case DRM_MODE_CONNECTOR_DPI:
      return "DPI";
    default:
      return "Unknown";
  }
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
// not take the CRTC of another display away from it.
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
    if (other->connection == DRM_MODE_CONNECTED && other->encoder_id != 0) {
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
// encoder allows that no other connected connector or earlier output uses (on
// a fresh boot, the union of all encoders' masks). Returns 0 when there is
// none.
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
    const int64_t lines = static_cast<int64_t>(mode.htotal) * mode.vtotal;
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

  // First plan every connector that can be driven, so the CRTC chosen for one
  // output is never given to the next one.
  struct Plan {
    uint32_t connector_id = 0;
    uint32_t crtc_id = 0;
    uint32_t connector_type = 0;
    uint32_t connector_type_id = 0;
    drmModeModeInfo mode = {};
  };
  std::vector<Plan> plans;
  for (int c = 0; c < resources->count_connectors &&
                  plans.size() < kMaxOutputs;
       ++c) {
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

    std::vector<uint32_t> used =
        CrtcsUsedByOtherConnectors(fd, resources, connector->connector_id);
    for (const Plan& plan : plans) {
      used.push_back(plan.crtc_id);
    }
    const uint32_t crtc_id = ChooseCrtc(fd, resources, connector, used);
    if (crtc_id == 0) {
      LOG(WARNING) << "No free CRTC for connector "
                   << connector->connector_id << " on " << path << ".";
      drmModeFreeConnector(connector);
      continue;
    }

    const drmModeModeInfo* chosen = nullptr;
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
    if (chosen) {
      Plan plan;
      plan.connector_id = connector->connector_id;
      plan.crtc_id = crtc_id;
      plan.connector_type = connector->connector_type;
      plan.connector_type_id = connector->connector_type_id;
      plan.mode = *chosen;
      plans.push_back(plan);
    }
    drmModeFreeConnector(connector);
  }
  drmModeFreeResources(resources);

  if (plans.empty()) {
    VLOG(1) << path << " has no connected output that can be modeset.";
    return false;
  }

  if (drmSetMaster(fd) != 0) {
    PLOG(ERROR) << "Could not become DRM master on " << path
                << " (another compositor may own the display)";
    return false;
  }

  std::vector<State> started;
  int x_offset = 0;
  for (const Plan& plan : plans) {
    State state;
    state.info.connector_id = plan.connector_id;
    state.info.crtc_id = plan.crtc_id;
    state.info.size = gfx::Size(plan.mode.hdisplay, plan.mode.vdisplay);
    state.info.refresh_milli_hz = RefreshMilliHzForMode(plan.mode);
    state.info.origin = gfx::Point(x_offset, 0);
    state.info.name = "LDE-" + std::to_string(started.size() + 1);
    state.info.connector_name =
        std::string(ConnectorTypeName(plan.connector_type)) + "-" +
        std::to_string(plan.connector_type_id);

    const uint32_t width = static_cast<uint32_t>(state.info.size.width());
    const uint32_t height = static_cast<uint32_t>(state.info.size.height());
    bool ok = CreateBuffer(fd, width, height, &state.buffers[0]);
    if (ok) {
      ok = CreateBuffer(fd, width, height, &state.buffers[1]);
    }
    uint32_t connector_id = plan.connector_id;
    drmModeModeInfo mode = plan.mode;
    if (ok && drmModeSetCrtc(fd, plan.crtc_id, state.buffers[0].fb_id, 0, 0,
                             &connector_id, 1, &mode) != 0) {
      PLOG(ERROR) << "drmModeSetCrtc failed on " << path << " connector "
                  << plan.connector_id;
      ok = false;
    }
    if (!ok) {
      DestroyBuffer(fd, &state.buffers[0]);
      DestroyBuffer(fd, &state.buffers[1]);
      continue;
    }

    state.front_index = 0;
    state.draw_index = 1;
    state.pending_index = 1;
    state.flip_pending = false;
    state.flip_completed = false;
    state.flip_failure_logged = false;
    LOG(INFO) << "DRM/KMS output " << path << " CRTC " << state.info.crtc_id
              << " connector " << state.info.connector_id << " ("
              << state.info.connector_name << "): "
              << state.info.size.width() << "x" << state.info.size.height()
              << " at " << state.info.refresh_milli_hz << " mHz, at "
              << state.info.origin.x() << "," << state.info.origin.y() << ".";
    x_offset += state.info.size.width();
    started.push_back(std::move(state));
  }

  if (started.empty()) {
    drmDropMaster(fd);
    return false;
  }

  fd_ = fd;
  device_path_ = path;
  master_ = true;
  states_ = std::move(started);
  return true;
}

bool LdeDrmOutput::CreateBuffer(int fd,
                                uint32_t width,
                                uint32_t height,
                                Buffer* buffer) {
  if (width == 0 || height == 0 || width > kMaxModeDimension ||
      height > kMaxModeDimension) {
    LOG(ERROR) << "Refusing a " << width << "x" << height
               << " dumb buffer: the size is not a valid frame size.";
    return false;
  }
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
  for (State& state : states_) {
    // Turn each output off so the console gets the display back.
    if (drmModeSetCrtc(fd_, state.info.crtc_id, 0, 0, 0, nullptr, 0,
                       nullptr) != 0) {
      VLOG(1) << "Could not turn off CRTC " << state.info.crtc_id << " on "
              << device_path_ << ".";
    }
    DestroyBuffer(fd_, &state.buffers[0]);
    DestroyBuffer(fd_, &state.buffers[1]);
  }
  if (master_) {
    drmDropMaster(fd_);
  }
  close(fd_);
  fd_ = -1;
  device_path_.clear();
  master_ = false;
  states_.clear();
}

bool LdeDrmOutput::Present(size_t index) {
  if (fd_ < 0 || index >= states_.size() || states_[index].flip_pending) {
    return false;
  }
  State& state = states_[index];
  const uint32_t fb_id = state.buffers[state.draw_index].fb_id;
  if (fb_id == 0) {
    return false;
  }
  if (drmModePageFlip(fd_, state.info.crtc_id, fb_id, DRM_MODE_PAGE_FLIP_EVENT,
                      &state) != 0) {
    if (!state.flip_failure_logged) {
      PLOG(ERROR) << "drmModePageFlip failed on output " << index << " (CRTC "
                  << state.info.crtc_id << ")";
      state.flip_failure_logged = true;
    }
    return false;
  }
  state.flip_failure_logged = false;
  state.pending_index = state.draw_index;
  state.flip_pending = true;
  return true;
}

uint32_t LdeDrmOutput::HandleEvents() {
  if (fd_ < 0) {
    return 0;
  }
  for (State& state : states_) {
    state.flip_completed = false;
  }
  drmEventContext context = {};
  context.version = DRM_EVENT_CONTEXT_VERSION;
  context.page_flip_handler = &LdeDrmOutput::OnPageFlipEvent;
  const int ret = drmHandleEvent(fd_, &context);
  if (ret != 0 && errno != EAGAIN && errno != EINTR) {
    VLOG(1) << "drmHandleEvent failed on " << device_path_ << ": "
            << std::strerror(errno);
  }
  uint32_t completed = 0;
  for (size_t i = 0; i < states_.size(); ++i) {
    if (!states_[i].flip_completed) {
      continue;
    }
    states_[i].flip_completed = false;
    if (i < 32) {
      completed |= (1u << i);
    }
  }
  return completed;
}

// static
void LdeDrmOutput::OnPageFlipEvent(int,
                                   unsigned int,
                                   unsigned int,
                                   unsigned int,
                                   void* user_data) {
  auto* state = static_cast<State*>(user_data);
  if (!state) {
    return;
  }
  state->flip_pending = false;
  state->flip_completed = true;
  state->front_index = state->pending_index;
  state->draw_index = 1 - state->front_index;
}

}  // namespace kibaos
