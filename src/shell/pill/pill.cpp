#include "shell/pill/pill.h"

#include "compositors/compositor_platform.h"
#include "config/config_service.h"
#include "config/config_types.h"
#include "core/log.h"
#include "core/ui_phase.h"
#include "dbus/network/inetwork_service.h"
#include "dbus/network/network_types.h"
#include "dbus/upower/upower_service.h"
#include "kiba/assistant_client.h"
#include "render/render_context.h"
#include "render/scene/node.h"
#include "shell/panel/panel_manager.h"
#include "shell/wayland/layer_surface.h"
#include "time/time_format.h"
#include "ui/builders.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "wayland/surface.h"
#include "wayland/wayland_connection.h"
#include "wayland/wayland_seat.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <linux/input-event-codes.h>

namespace {
  constexpr Logger kLog("pill");

  // Logical geometry carried over from the KibaOS island: a 212 x 32 DIP pill
  // 6 DIP below the top edge, with a full capsule radius.
  constexpr float kPillWidth = 212.0F;
  constexpr float kPillHeight = 32.0F;
  constexpr float kPillTopMargin = 6.0F;
  // The left end of the pill is the KibaAI button. A press that starts inside
  // this many DIP from the left edge talks to the assistant instead of opening
  // the control centre.
  constexpr float kAssistantZoneWidth = 40.0F;

  // Press feedback of the pill: a soft squash while it is held, then a spring
  // back to full size. A fast tap gets a small bounce, a slow press stays calm.
  constexpr float kPressedScale = 0.955F;

  std::string batteryText(const UPowerState& state) {
    return std::format("{:.0F}%", state.percentage);
  }
} // namespace

Pill::Pill() = default;

Pill::~Pill() {
  for (auto& inst : m_instances) {
    inst->animations.cancelAll();
  }
  m_instances.clear();
}

void Pill::initialize(
    WaylandConnection& wayland, CompositorPlatform& platform, ConfigService* config, RenderContext* renderContext,
    UPowerService* upower, INetworkService* network, KibaAssistantClient* assistant
) {
  m_wayland = &wayland;
  m_platform = &platform;
  m_config = config;
  m_renderContext = renderContext;
  m_upower = upower;
  m_network = network;
  m_assistant = assistant;
}

float Pill::pillScale() const {
  if (m_config == nullptr) {
    return 1.0F;
  }
  return std::max(0.5F, m_config->config().accessibility.uiScale);
}

std::uint32_t Pill::pillWidth(float scale) const {
  return static_cast<std::uint32_t>(std::max(1.0F, std::round(kPillWidth * scale)));
}

std::uint32_t Pill::pillHeight(float scale) const {
  return static_cast<std::uint32_t>(std::max(1.0F, std::round(kPillHeight * scale)));
}

void Pill::requestLayout() {
  for (auto& inst : m_instances) {
    if (inst->surface != nullptr) {
      inst->surface->requestLayout();
    }
  }
}

void Pill::requestRedraw() {
  for (auto& inst : m_instances) {
    if (inst->surface != nullptr) {
      inst->surface->requestRedraw();
    }
  }
}

void Pill::onTimeTick() {
  for (auto& inst : m_instances) {
    if (inst->surface != nullptr) {
      inst->surface->requestUpdate();
    }
  }
}

void Pill::refreshContent() {
  for (auto& inst : m_instances) {
    if (inst->surface != nullptr) {
      inst->surface->requestUpdate();
    }
  }
}

void Pill::onOutputChange() {
  if (m_wayland == nullptr || m_renderContext == nullptr) {
    return;
  }
  ensureSurfaces();
  requestLayout();
}

void Pill::destroySurfaces() {
  for (auto& inst : m_instances) {
    inst->animations.cancelAll();
  }
  m_instances.clear();
}

void Pill::ensureSurfaces() {
  if (m_wayland == nullptr || m_renderContext == nullptr) {
    return;
  }

  // Drop instances whose output went away or has no usable geometry yet.
  std::erase_if(m_instances, [this](const std::unique_ptr<Instance>& inst) {
    if (inst->output == nullptr) {
      return true;
    }
    const WaylandOutput* wlOutput = m_wayland->findOutputByWl(inst->output);
    return wlOutput == nullptr || !wlOutput->done || !wlOutput->hasUsableGeometry();
  });

  const float layoutScale = pillScale();
  const std::uint32_t width = pillWidth(layoutScale);
  const std::uint32_t height = pillHeight(layoutScale);
  const std::int32_t topMargin =
      static_cast<std::int32_t>(std::max(0.0F, std::round(kPillTopMargin * layoutScale)));

  for (const WaylandOutput& output : m_wayland->outputs()) {
    if (!output.done || output.output == nullptr || !output.hasUsableGeometry()) {
      continue;
    }

    const auto existing = std::ranges::find_if(m_instances, [&output](const auto& inst) {
      return inst != nullptr && inst->output == output.output;
    });
    if (existing != m_instances.end()) {
      (*existing)->uiLayoutScale = layoutScale;
      if ((*existing)->surface != nullptr) {
        if ((*existing)->surface->width() != width || (*existing)->surface->height() != height) {
          (*existing)->surface->requestSize(width, height);
        }
        if ((*existing)->surface->marginTop() != topMargin) {
          (*existing)->surface->setMargins(topMargin, 0, 0, 0);
        }
      }
      continue;
    }

    auto inst = std::make_unique<Instance>();
    inst->output = output.output;
    inst->uiLayoutScale = layoutScale;

    // Overlay layer: the pill floats above the stock LumenDE bar without
    // changing the bar itself.
    auto surfaceConfig = LayerSurfaceConfig{
        .nameSpace = "lumende-pill",
        .layer = LayerShellLayer::Overlay,
        .anchor = LayerShellAnchor::Top,
        .width = width,
        .height = height,
        .exclusiveZone = 0,
        .marginTop = topMargin,
        .marginRight = 0,
        .marginBottom = 0,
        .marginLeft = 0,
        .keyboard = LayerShellKeyboard::None,
        .defaultWidth = width,
        .defaultHeight = height,
        .prewarmBlur = false,
    };

    inst->surface = std::make_unique<LayerSurface>(*m_wayland, std::move(surfaceConfig));
    inst->surface->setRenderContext(m_renderContext);
    auto* instPtr = inst.get();
    inst->surface->setConfigureCallback([instPtr](std::uint32_t /*width*/, std::uint32_t /*height*/) {
      instPtr->surface->requestLayout();
    });
    inst->surface->setPrepareFrameCallback([this, instPtr](bool needsUpdate, bool needsLayout) {
      prepareFrame(*instPtr, needsUpdate, needsLayout);
    });
    inst->surface->setAnimationManager(&inst->animations);

    if (!inst->surface->initialize(output.output)) {
      kLog.warn("pill: failed to initialize surface on {}", output.connectorName);
      continue;
    }

    inst->wlSurface = inst->surface->wlSurface();
    m_instances.push_back(std::move(inst));
  }
}

void Pill::prepareFrame(Instance& inst, bool needsUpdate, bool needsLayout) {
  if (m_renderContext == nullptr || inst.surface == nullptr) {
    return;
  }

  const auto width = inst.surface->width();
  const auto height = inst.surface->height();
  if (width == 0 || height == 0) {
    return;
  }

  m_renderContext->makeCurrent(inst.surface->renderTarget());

  const bool needsSceneBuild = inst.sceneRoot == nullptr
      || static_cast<std::uint32_t>(std::round(inst.sceneRoot->width())) != width
      || static_cast<std::uint32_t>(std::round(inst.sceneRoot->height())) != height;
  if (needsSceneBuild) {
    UiPhaseScope layoutPhase(UiPhase::Layout);
    buildScene(inst, width, height);
  }

  if ((needsUpdate || needsLayout || needsSceneBuild) && inst.sceneRoot != nullptr) {
    UiPhaseScope layoutPhase(UiPhase::Layout);
    updateContent(inst);
  }
}

void Pill::buildScene(Instance& inst, std::uint32_t width, std::uint32_t height) {
  uiAssertNotRendering("Pill::buildScene");
  if (m_renderContext == nullptr || inst.surface == nullptr) {
    return;
  }

  const auto w = static_cast<float>(width);
  const auto h = static_cast<float>(height);
  const float s = inst.uiLayoutScale;
  const float radius = h * 0.5F;

  inst.sceneRoot = ui::node({});
  inst.sceneRoot->setSize(w, h);
  inst.sceneRoot->setOpacity(1.0F);
  inst.surface->setSceneRoot(inst.sceneRoot.get());

  auto capsule = ui::box({
      .out = &inst.capsule,
      .width = w,
      .height = h,
      .configure = [w, h, radius](Box& box) {
        // Surface role keeps the LumenDE palette: the pill follows the active
        // theme instead of hard-coding a colour.
        box.setFill(ColorSpec{.role = ColorRole::Surface, .alpha = 0.96F});
        box.setBorder(colorSpecFromRole(ColorRole::OutlineVariant), Style::borderWidth);
        box.setRadius(radius);
        box.setPosition(0.0F, 0.0F);
        box.setTransformOrigin(w * 0.5F, h * 0.5F);
        box.setZIndex(0);
      },
  });

  auto row = ui::row(
      {
          .align = FlexAlign::Center,
          .justify = FlexJustify::Start,
          .gap = Style::spaceSm * s,
          .paddingH = Style::spaceMd * s,
          .width = w,
          .height = h,
      },
      ui::glyph({
          .out = &inst.assistantGlyph,
          .glyph = "sparkles",
          .glyphSize = (Style::baseGlyphSize + 2.0F) * s,
          .color = colorSpecFromRole(ColorRole::Primary),
      }),
      ui::label({
          .out = &inst.clockLabel,
          .text = "--:--",
          .fontSize = Style::fontSizeBody * s,
          .fontWeight = FontWeight::Medium,
          .color = colorSpecFromRole(ColorRole::OnSurface),
      }),
      ui::spacer(),
      ui::glyph({
          .out = &inst.networkGlyph,
          .glyph = "wifi",
          .glyphSize = Style::baseGlyphSize * s,
          .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
      }),
      ui::glyph({
          .out = &inst.batteryGlyph,
          .glyph = "battery-3",
          .glyphSize = Style::baseGlyphSize * s,
          .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
      }),
      ui::label({
          .out = &inst.batteryLabel,
          .text = "",
          .fontSize = Style::fontSizeCaption * s,
          .fontWeight = FontWeight::Normal,
          .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
      })
  );
  row->setPosition(0.0F, 0.0F);
  row->setZIndex(1);
  capsule->addChild(std::move(row));

  inst.sceneRoot->addChild(std::move(capsule));
  inst.clockText.clear();
  applyPressScale(inst);
}

void Pill::updateContent(Instance& inst) {
  const float s = inst.uiLayoutScale;

  // Clock: HH:MM by default, like the KibaOS island.
  const std::string clock = formatLocalTime("%H:%M");
  if (inst.clockLabel != nullptr && clock != inst.clockText) {
    inst.clockText = clock;
    inst.clockLabel->setText(clock);
  }

  // KibaAI assistant button: the sparkle is primary when the assistant is
  // ready and not muted, muted grey otherwise, and it turns into the busy blue
  // while the assistant listens, thinks or speaks.
  if (inst.assistantGlyph != nullptr) {
    const KibaAssistantSnapshot snapshot =
        m_assistant != nullptr ? m_assistant->snapshot() : KibaAssistantSnapshot{};
    const bool available = snapshot.daemonReachable && snapshot.ready;
    const bool busy = KibaAssistantIsBusy(snapshot.state);
    const ColorSpec color = busy
        ? colorSpecFromRole(ColorRole::Primary)
        : (available && !snapshot.muted ? colorSpecFromRole(ColorRole::Primary)
                                        : colorSpecFromRole(ColorRole::OnSurfaceVariant));
    inst.assistantGlyph->setGlyphSize((busy ? Style::baseGlyphSize + 3.0F : Style::baseGlyphSize + 2.0F) * s);
    inst.assistantGlyph->setColor(color);
  }

  // Wi-Fi: only shown when the network service is available.
  if (inst.networkGlyph != nullptr) {
    const bool showNetwork = m_network != nullptr && m_network->available();
    inst.networkGlyph->setVisible(showNetwork);
    if (showNetwork) {
      const NetworkState& state = m_network->state();
      inst.networkGlyph->setGlyph(state.wirelessEnabled ? "wifi" : "wifi-off");
      inst.networkGlyph->setGlyphSize(Style::baseGlyphSize * s);
      inst.networkGlyph->setColor(
          state.connected ? colorSpecFromRole(ColorRole::OnSurface) : colorSpecFromRole(ColorRole::OnSurfaceVariant)
      );
    }
  }

  // Battery: hidden on machines without a battery (desktops, many VMs).
  const UPowerState* power = m_upower != nullptr ? &m_upower->state() : nullptr;
  const bool showBattery = power != nullptr && power->isPresent;
  if (inst.batteryGlyph != nullptr) {
    inst.batteryGlyph->setVisible(showBattery);
    if (showBattery) {
      inst.batteryGlyph->setGlyph(batteryGlyphName(power->percentage, power->state, power->powerSupply));
      inst.batteryGlyph->setGlyphSize(Style::baseGlyphSize * s);
      inst.batteryGlyph->setColor(
          power->state == BatteryState::Charging ? colorSpecFromRole(ColorRole::Primary)
                                                 : colorSpecFromRole(ColorRole::OnSurface)
      );
    }
  }
  if (inst.batteryLabel != nullptr) {
    inst.batteryLabel->setVisible(showBattery);
    if (showBattery) {
      const std::string text = batteryText(*power);
      inst.batteryLabel->setText(text);
      inst.batteryLabel->setFontSize(Style::fontSizeCaption * s);
    }
  }
}

void Pill::applyPressScale(Instance& inst) {
  if (inst.capsule != nullptr) {
    inst.capsule->setScale(inst.pressScale);
  }
}

void Pill::startPressSpring(Instance& inst, float target, bool bounce) {
  const float from = inst.pressScale;
  if (inst.pressAnimId != 0) {
    inst.animations.cancel(inst.pressAnimId);
    inst.pressAnimId = 0;
  }
  inst.pressAnimId = inst.animations.spring(
      from, target, bounce ? lumende::motion::kFlickSpring : lumende::motion::kSettleSpring,
      [this, &inst](float value) {
        inst.pressScale = value;
        applyPressScale(inst);
        if (inst.surface != nullptr) {
          inst.surface->requestRedraw();
        }
      },
      [&inst] { inst.pressAnimId = 0; }
  );
}

bool Pill::onPointerEvent(const PointerEvent& event) {
  bool consumed = false;

  for (auto& inst : m_instances) {
    if (inst->surface == nullptr) {
      continue;
    }

    switch (event.type) {
    case PointerEvent::Type::Enter:
      if (event.surface == inst->wlSurface) {
        inst->pointerInside = true;
        inst->pointerX = static_cast<float>(event.sx);
        inst->pointerY = static_cast<float>(event.sy);
        inst->inputDispatcher.pointerEnter(static_cast<float>(event.sx), static_cast<float>(event.sy), event.serial);
      }
      break;
    case PointerEvent::Type::Leave:
      if (event.surface == inst->wlSurface) {
        inst->pointerInside = false;
        inst->pressed = false;
        inst->inputDispatcher.pointerLeave();
        if (std::abs(inst->pressScale - 1.0F) > 1.0e-4F) {
          startPressSpring(*inst, 1.0F, false);
        }
      }
      break;
    case PointerEvent::Type::Motion:
      if (inst->pointerInside) {
        inst->pointerX = static_cast<float>(event.sx);
        inst->pointerY = static_cast<float>(event.sy);
        inst->inputDispatcher.pointerMotion(static_cast<float>(event.sx), static_cast<float>(event.sy), 0);
      }
      break;
    case PointerEvent::Type::Button: {
      if (event.surface != inst->wlSurface) {
        break;
      }
      const float sx = static_cast<float>(event.sx);
      const float sy = static_cast<float>(event.sy);
      const float s = inst->uiLayoutScale;
      const float w = static_cast<float>(pillWidth(s));
      const float h = static_cast<float>(pillHeight(s));
      const bool inside = sx >= 0.0F && sx < w && sy >= 0.0F && sy < h;
      consumed = true;
      if (event.button != BTN_LEFT || !inside) {
        break;
      }
      if (event.pressed) {
        inst->pressed = true;
        inst->pressX = sx;
        inst->pressOnAssistant = sx < kAssistantZoneWidth * s;
        startPressSpring(*inst, kPressedScale, false);
      } else if (inst->pressed) {
        inst->pressed = false;
        // Release: spring back. A quick tap gets a small bounce.
        startPressSpring(*inst, 1.0F, true);
        if (inst->pressOnAssistant) {
          if (m_assistant != nullptr) {
            if (KibaAssistantIsBusy(m_assistant->snapshot().state)) {
              m_assistant->stopTalking();
            } else {
              m_assistant->talk();
            }
          }
        } else {
          PanelManager::instance().togglePanel("control-center");
        }
      }
      break;
    }
    case PointerEvent::Type::Axis:
      break;
    }
  }

  return consumed;
}
