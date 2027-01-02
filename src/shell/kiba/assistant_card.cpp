#include "shell/kiba/assistant_card.h"

#include "config/config_service.h"
#include "config/config_types.h"
#include "core/log.h"
#include "core/ui_phase.h"
#include "render/render_context.h"
#include "render/scene/node.h"
#include "shell/wayland/layer_surface.h"
#include "ui/builders.h"
#include "ui/controls/progress_bar.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "wayland/surface.h"
#include "wayland/wayland_connection.h"

#include <algorithm>
#include <cmath>

namespace {
  constexpr Logger kLog("kiba-card");

  // Logical geometry: a 300 x 64 DIP card floating above the bottom centre,
  // clear of the dock.
  constexpr float kCardWidth = 300.0F;
  constexpr float kCardHeight = 64.0F;
  constexpr float kCardBottomMargin = 96.0F;
  constexpr float kRevealRiseDip = 8.0F;
  constexpr float kRevealScaleFrom = 0.94F;

  bool cardShouldShow(const KibaAssistantSnapshot& snapshot, bool answerHold) {
    return snapshot.daemonReachable
        && (KibaAssistantIsBusy(snapshot.state) || snapshot.state == KibaAssistantState::Setup || answerHold);
  }
} // namespace

KibaAssistantCard::KibaAssistantCard() = default;

KibaAssistantCard::~KibaAssistantCard() {
  for (auto& inst : m_instances) {
    inst->animations.cancelAll();
  }
  m_instances.clear();
}

void KibaAssistantCard::initialize(
    WaylandConnection& wayland, CompositorPlatform& platform, ConfigService* config, RenderContext* renderContext,
    KibaAssistantClient* assistant
) {
  m_wayland = &wayland;
  m_platform = &platform;
  m_config = config;
  m_renderContext = renderContext;
  m_assistant = assistant;
}

float KibaAssistantCard::cardScale() const {
  if (m_config == nullptr) {
    return 1.0F;
  }
  return std::max(0.5F, m_config->config().accessibility.uiScale);
}

std::uint32_t KibaAssistantCard::cardWidth(float scale) const {
  return static_cast<std::uint32_t>(std::max(1.0F, std::round(kCardWidth * scale)));
}

std::uint32_t KibaAssistantCard::cardHeight(float scale) const {
  return static_cast<std::uint32_t>(std::max(1.0F, std::round(kCardHeight * scale)));
}

void KibaAssistantCard::requestLayout() {
  for (auto& inst : m_instances) {
    if (inst->surface != nullptr) {
      inst->surface->requestLayout();
    }
  }
}

void KibaAssistantCard::requestRedraw() {
  for (auto& inst : m_instances) {
    if (inst->surface != nullptr) {
      inst->surface->requestRedraw();
    }
  }
}

void KibaAssistantCard::onOutputChange() {
  if (m_wayland == nullptr || m_renderContext == nullptr) {
    return;
  }
  ensureSurfaces();
  requestLayout();
}

void KibaAssistantCard::onAssistantChanged() {
  for (auto& inst : m_instances) {
    if (inst->surface != nullptr) {
      inst->surface->requestUpdate();
    }
  }
}

void KibaAssistantCard::setAnswer(const std::string& question, const std::string& answer) {
  m_topLine = question.empty() ? "KibaAI" : question;
  m_caption = answer;
  m_answerHold = true;
  m_answerTimer.start(std::chrono::milliseconds(6000), [this] {
    m_answerHold = false;
    onAssistantChanged();
  });
  onAssistantChanged();
}

void KibaAssistantCard::onLevel(double rms) {
  const auto level = static_cast<float>(std::clamp(rms, 0.0, 1.0));
  if (std::abs(level - m_level) < 1.0e-3F) {
    return;
  }
  m_level = level;
  for (auto& inst : m_instances) {
    if (inst->levelBar != nullptr) {
      inst->levelBar->setProgress(m_level);
    }
    if (inst->surface != nullptr) {
      inst->surface->requestRedraw();
    }
  }
}

void KibaAssistantCard::destroySurfaces() {
  for (auto& inst : m_instances) {
    inst->animations.cancelAll();
  }
  m_instances.clear();
}

void KibaAssistantCard::ensureSurfaces() {
  if (m_wayland == nullptr || m_renderContext == nullptr) {
    return;
  }

  std::erase_if(m_instances, [this](const std::unique_ptr<Instance>& inst) {
    if (inst->output == nullptr) {
      return true;
    }
    const WaylandOutput* wlOutput = m_wayland->findOutputByWl(inst->output);
    return wlOutput == nullptr || !wlOutput->done || !wlOutput->hasUsableGeometry();
  });

  const float layoutScale = cardScale();
  const std::uint32_t width = cardWidth(layoutScale);
  const std::uint32_t height = cardHeight(layoutScale);
  const std::int32_t bottomMargin =
      static_cast<std::int32_t>(std::max(0.0F, std::round(kCardBottomMargin * layoutScale)));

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
        if ((*existing)->surface->marginBottom() != bottomMargin) {
          (*existing)->surface->setMargins(0, 0, bottomMargin, 0);
        }
      }
      continue;
    }

    auto inst = std::make_unique<Instance>();
    inst->output = output.output;
    inst->uiLayoutScale = layoutScale;

    auto surfaceConfig = LayerSurfaceConfig{
        .nameSpace = "lumende-kiba-card",
        .layer = LayerShellLayer::Top,
        .anchor = LayerShellAnchor::Bottom,
        .width = width,
        .height = height,
        .exclusiveZone = 0,
        .marginTop = 0,
        .marginRight = 0,
        .marginBottom = bottomMargin,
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
      kLog.warn("assistant card: failed to initialize surface on {}", output.connectorName);
      continue;
    }
    // The card is a glance, not a target: clicks pass through to the desktop.
    inst->surface->setInputRegion({});

    m_instances.push_back(std::move(inst));
  }
}

void KibaAssistantCard::prepareFrame(Instance& inst, bool needsUpdate, bool needsLayout) {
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

void KibaAssistantCard::buildScene(Instance& inst, std::uint32_t width, std::uint32_t height) {
  uiAssertNotRendering("KibaAssistantCard::buildScene");
  if (m_renderContext == nullptr || inst.surface == nullptr) {
    return;
  }

  const auto w = static_cast<float>(width);
  const auto h = static_cast<float>(height);
  const float s = inst.uiLayoutScale;
  const float radius = Style::radiusXl * s;

  inst.sceneRoot = ui::node({});
  inst.sceneRoot->setSize(w, h);
  inst.sceneRoot->setTransformOrigin(w * 0.5F, h * 0.5F);
  inst.sceneRoot->setOpacity(inst.reveal > 0.0F ? inst.reveal : 0.0F);
  inst.surface->setSceneRoot(inst.sceneRoot.get());

  auto card = ui::box({
      .out = &inst.card,
      .width = w,
      .height = h,
      .configure = [w, h, radius](Box& box) {
        box.setFill(colorSpecFromRole(ColorRole::SurfaceContainerHigh));
        box.setBorder(colorSpecFromRole(ColorRole::OutlineVariant), Style::borderWidth);
        box.setRadius(radius);
        box.setPosition(0.0F, 0.0F);
      },
  });

  auto row = ui::row(
      {
          .align = FlexAlign::Center,
          .justify = FlexJustify::Start,
          .gap = Style::spaceMd * s,
          .padding = Style::spaceMd * s,
          .width = w,
          .height = h,
      },
      ui::glyph({
          .out = &inst.glyph,
          .glyph = "sparkles",
          .glyphSize = (Style::baseGlyphSize + 6.0F) * s,
          .color = colorSpecFromRole(ColorRole::Primary),
      }),
      ui::column(
          {
              .align = FlexAlign::Start,
              .justify = FlexJustify::Center,
              .gap = Style::spaceXs * s,
              .widthPolicy = FlexSizePolicy::Fill,
              .flexGrow = 1.0F,
          },
          ui::label({
              .out = &inst.statusLabel,
              .text = "",
              .fontSize = Style::fontSizeBody * s,
              .fontWeight = FontWeight::Medium,
              .color = colorSpecFromRole(ColorRole::OnSurface),
              .maxLines = 1,
              .ellipsize = TextEllipsize::End,
          }),
          ui::label({
              .out = &inst.questionLabel,
              .text = "",
              .fontSize = Style::fontSizeCaption * s,
              .fontWeight = FontWeight::Normal,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
              .maxLines = 1,
              .ellipsize = TextEllipsize::End,
          }),
          ui::progressBar({
              .out = &inst.levelBar,
              .progress = m_level,
              .height = 4.0F * s,
              .configure = [s](ProgressBar& bar) {
                bar.setFill(colorSpecFromRole(ColorRole::Primary));
                bar.setTrack(colorSpecFromRole(ColorRole::SurfaceContainerHighest));
                bar.setRadius(2.0F * s);
              },
          })
      )
  );
  row->setPosition(0.0F, 0.0F);
  card->addChild(std::move(row));

  inst.sceneRoot->addChild(std::move(card));
  inst.shownStatus.clear();
  inst.shownQuestion.clear();
  applyReveal(inst);
}

void KibaAssistantCard::updateContent(Instance& inst) {
  const KibaAssistantSnapshot snapshot =
      m_assistant != nullptr ? m_assistant->snapshot() : KibaAssistantSnapshot{};
  const bool active = KibaAssistantIsBusy(snapshot.state) || snapshot.state == KibaAssistantState::Setup;
  const bool show = cardShouldShow(snapshot, m_answerHold);

  std::string status;
  std::string caption;
  if (snapshot.daemonReachable && active) {
    status = snapshot.status.empty() ? kibaAssistantStateText(snapshot.state) : snapshot.status;
  } else if (snapshot.daemonReachable && m_answerHold) {
    status = m_topLine;
    caption = m_caption;
  }
  if (inst.statusLabel != nullptr && status != inst.shownStatus) {
    inst.shownStatus = status;
    inst.statusLabel->setText(status);
  }
  if (inst.questionLabel != nullptr && caption != inst.shownQuestion) {
    inst.shownQuestion = caption;
    inst.questionLabel->setText(caption);
  }

  startReveal(inst, show ? 1.0F : 0.0F);
}

void KibaAssistantCard::startReveal(Instance& inst, float target) {
  if (std::abs(inst.revealTarget - target) < 1.0e-4F && inst.revealAnimId != 0) {
    return;
  }
  inst.revealTarget = target;
  if (inst.revealAnimId != 0) {
    inst.animations.cancel(inst.revealAnimId);
    inst.revealAnimId = 0;
  }
  if (std::abs(inst.reveal - target) < 1.0e-3F && inst.revealAnimId == 0 && target == inst.reveal) {
    return;
  }
  inst.revealAnimId = inst.animations.spring(
      inst.reveal, target,
      target > inst.reveal ? lumende::motion::kQuickSpring : lumende::motion::kSettleSpring,
      [this, &inst](float value) {
        inst.reveal = value;
        applyReveal(inst);
        if (inst.surface != nullptr) {
          inst.surface->requestRedraw();
        }
      },
      [&inst] {
        inst.reveal = inst.revealTarget;
        applyReveal(inst);
        inst.revealAnimId = 0;
        if (inst.surface != nullptr) {
          inst.surface->requestRedraw();
        }
      }
  );
}

void KibaAssistantCard::applyReveal(Instance& inst) {
  if (inst.sceneRoot == nullptr) {
    return;
  }
  const float reveal = std::clamp(inst.reveal, 0.0F, 1.0F);
  inst.sceneRoot->setVisible(reveal > 0.001F);
  inst.sceneRoot->setOpacity(reveal);
  const float rise = (1.0F - reveal) * kRevealRiseDip * inst.uiLayoutScale;
  const float scale = kRevealScaleFrom + (1.0F - kRevealScaleFrom) * reveal;
  inst.sceneRoot->setScale(scale);
  inst.sceneRoot->setTranslate(0.0F, rise);
}
