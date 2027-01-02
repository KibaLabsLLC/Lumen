#pragma once

#include "core/timer_manager.h"
#include "kiba/assistant_client.h"
#include "render/animation/animation_manager.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class Box;
class ConfigService;
class CompositorPlatform;
class Glyph;
class Label;
class LayerSurface;
class Node;
class ProgressBar;
class RenderContext;
class WaylandConnection;
struct wl_output;

// LumenDE KibaAI card: a floating, click-through card above the bottom centre
// that shows what the Gummi assistant is doing, the question heard and a level
// bar while it listens. It rises and fades in on a spring when the assistant
// becomes active and settles back out when it is idle.
class KibaAssistantCard {
public:
  KibaAssistantCard();
  ~KibaAssistantCard();

  KibaAssistantCard(const KibaAssistantCard&) = delete;
  KibaAssistantCard& operator=(const KibaAssistantCard&) = delete;

  void initialize(
      WaylandConnection& wayland, CompositorPlatform& platform, ConfigService* config,
      RenderContext* renderContext, KibaAssistantClient* assistant
  );
  void onOutputChange();
  void requestLayout();
  void requestRedraw();

  // Assistant client callbacks. They only mark the card dirty; the change is
  // drawn on the next frame.
  void onAssistantChanged();
  void setAnswer(const std::string& question, const std::string& answer);
  void onLevel(double rms);

private:
  struct Instance {
    wl_output* output = nullptr;
    float uiLayoutScale = 1.0F;
    std::unique_ptr<LayerSurface> surface;
    // sceneRoot must be destroyed before `animations`: ~Node() calls cancelForOwner().
    AnimationManager animations;
    std::unique_ptr<Node> sceneRoot;

    Box* card = nullptr;
    Glyph* glyph = nullptr;
    Label* statusLabel = nullptr;
    Label* questionLabel = nullptr;
    ProgressBar* levelBar = nullptr;

    float reveal = 0.0F;
    float revealTarget = 0.0F;
    AnimationManager::Id revealAnimId = 0;
    std::string shownStatus;
    std::string shownQuestion;
  };

  float cardScale() const;
  std::uint32_t cardWidth(float scale) const;
  std::uint32_t cardHeight(float scale) const;
  void ensureSurfaces();
  void destroySurfaces();
  void prepareFrame(Instance& inst, bool needsUpdate, bool needsLayout);
  void buildScene(Instance& inst, std::uint32_t width, std::uint32_t height);
  void updateContent(Instance& inst);
  void startReveal(Instance& inst, float target);
  void applyReveal(Instance& inst);

  WaylandConnection* m_wayland = nullptr;
  CompositorPlatform* m_platform = nullptr;
  ConfigService* m_config = nullptr;
  RenderContext* m_renderContext = nullptr;
  KibaAssistantClient* m_assistant = nullptr;
  std::vector<std::unique_ptr<Instance>> m_instances;

  // Last answer keeps the card up for a few seconds after the assistant is
  // idle again, then the hold timer drops it.
  Timer m_answerTimer;
  std::string m_topLine;
  std::string m_caption;
  bool m_answerHold = false;
  float m_level = 0.0F;
};
