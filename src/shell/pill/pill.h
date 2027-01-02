#pragma once

#include "render/animation/animation_manager.h"
#include "render/scene/input_dispatcher.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class Box;
class ConfigService;
class CompositorPlatform;
class Glyph;
class INetworkService;
class KibaAssistantClient;
class Label;
class LayerSurface;
class Node;
class RenderContext;
class UPowerService;
class WaylandConnection;
struct PointerEvent;
struct wl_output;
struct wl_surface;

// LumenDE dynamic pill: the floating top-centre island carried over from the
// KibaOS shell. It shows the KibaAI assistant button, the clock, Wi-Fi and the
// battery. Pressing the left end (the sparkle) starts or stops KibaAI talk;
// pressing the rest opens the control centre.
//
// The pill is its own layer-shell surface above the bar, so the taskbar and
// the surface theme stay exactly as LumenDE ships them.
class Pill {
public:
  Pill();
  ~Pill();

  Pill(const Pill&) = delete;
  Pill& operator=(const Pill&) = delete;

  void initialize(
      WaylandConnection& wayland, CompositorPlatform& platform, ConfigService* config,
      RenderContext* renderContext, UPowerService* upower, INetworkService* network,
      KibaAssistantClient* assistant
  );
  void onOutputChange();
  void requestLayout();
  void requestRedraw();
  // Called from the shared time tick (minute boundary): updates the clock.
  void onTimeTick();
  // Called when the battery, network or assistant state changed.
  void refreshContent();
  bool onPointerEvent(const PointerEvent& event);
  bool wantsSecondTicks() const noexcept { return false; }

private:
  struct Instance {
    wl_output* output = nullptr;
    float uiLayoutScale = 1.0F;
    std::unique_ptr<LayerSurface> surface;
    // sceneRoot must be destroyed before `animations`: ~Node() calls cancelForOwner().
    AnimationManager animations;
    std::unique_ptr<Node> sceneRoot;
    InputDispatcher inputDispatcher;
    wl_surface* wlSurface = nullptr;

    Box* capsule = nullptr;
    Glyph* assistantGlyph = nullptr;
    Label* clockLabel = nullptr;
    Glyph* networkGlyph = nullptr;
    Glyph* batteryGlyph = nullptr;
    Label* batteryLabel = nullptr;

    bool pointerInside = false;
    float pointerX = 0.0F;
    float pointerY = 0.0F;
    bool pressed = false;
    float pressX = 0.0F;
    bool pressOnAssistant = false;
    AnimationManager::Id pressAnimId = 0;
    float pressScale = 1.0F;
    std::string clockText;
  };

  float pillScale() const;
  std::uint32_t pillWidth(float scale) const;
  std::uint32_t pillHeight(float scale) const;
  void ensureSurfaces();
  void destroySurfaces();
  void prepareFrame(Instance& inst, bool needsUpdate, bool needsLayout);
  void buildScene(Instance& inst, std::uint32_t width, std::uint32_t height);
  void updateContent(Instance& inst);
  void startPressSpring(Instance& inst, float target, bool bounce);
  void applyPressScale(Instance& inst);

  WaylandConnection* m_wayland = nullptr;
  CompositorPlatform* m_platform = nullptr;
  ConfigService* m_config = nullptr;
  RenderContext* m_renderContext = nullptr;
  UPowerService* m_upower = nullptr;
  INetworkService* m_network = nullptr;
  KibaAssistantClient* m_assistant = nullptr;
  std::vector<std::unique_ptr<Instance>> m_instances;
};
