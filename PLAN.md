# Liquid Shell — plan and audit

Implementation target: the Ash/Aura shell in this checkout.
Behaviour source of truth: `liquid-shell-ash-implementation-spec.pdf`.
Gate: every phase lands behind `ash::features::kLiquidShell` (off by default).

## 0. Base and constraints

- Tree: KibaLabsLLC/Lumen, a pruned ChromiumOS Ash tree. It builds for
  `is_chromeos` only, and `lumen/main.cc` boots Ash in-process (see
  `lumen/BUILD.gn`, `lumen/ash_shell_init.cc`).
- There is no `gn`, `ninja` or clang toolchain in the workspace where this work
  is done, so no phase can be built or run there. Every phase must be built by
  the tree owner with `tools/lumen/fast_build.sh`.
- This tree has **no Ash unit tests**: there is no `*_unittest.cc` under `ash/`
  and no `ash_unittests` target. The brief's "build ash_unittests and run the
  new tests" step cannot be followed. The phase 1 physics was verified with a
  standalone `g++` harness instead (not committed — it lives outside the tree).

## 1. Audit: real paths in this tree

The brief asked to verify its class names. All of these were read here:

| Brief name | Real path / finding in this tree |
| --- | --- |
| `QuickSettingsView` | `ash/system/unified/quick_settings_view.{h,cc}`. Contents arrive through `AddTiles()`, `AddSliderView()`, `AddMediaView()`, `SetDetailedView()`. |
| Bubble creation | `UnifiedSystemTrayController::CreateQuickSettingsView(int max_height)` (`ash/system/unified/unified_system_tray_controller.cc:111`); the bubble adds it in `UnifiedSystemTrayBubble::Init` (`ash/system/unified/unified_system_tray_bubble.cc:52`). |
| `QuickSettingsSlider` | `ash/system/unified/quick_settings_slider.{h,cc}`. Derives `views::Slider`, adds a `Style` enum, overrides `OnPaint`, `GetThumbColor`, `GetTroughColor`, `UpdateAccessibleValue`. |
| Volume / brightness sliders | `ash/system/audio/unified_volume_view.{h,cc}`, `ash/system/brightness/unified_brightness_view.{h,cc}`. |
| `views::Slider` | `ui/views/controls/slider.h`. Owns the value, the mouse/key handling, the move animation and the accessible value. Its `OnMousePressed` / `OnMouseDragged` / `OnMouseReleased` / `OnKeyPressed` are private overrides, so a subclass may replace them but cannot call them. `SetValue()` is public and is the single write path. |
| `TrayBubbleView` | `ash/system/tray/tray_bubble_view.h`: `TrayBubbleView::InitParams`, `TrayBubbleType::kShelfPodBubble`, `AnchorMode::kView` / `kRect`. |
| `StatusAreaWidget` | `ash/system/status_area_widget.{h,cc}`. |
| `ShelfLayoutManager` | `ash/shelf/shelf_layout_manager.cc`; the status area's width is an input to the layout. |
| Shell containers | `ash/public/cpp/shell_window_ids.h`; created in `ash/wm/root_window_controller.cc`. The wallpaper container sits below the desk containers. |
| Colour system | `ui::ColorProvider` with cros tokens (`kCrosSysPrimary` and others, used across `ash/style/*`). KibaOS already overrides some ids in `ash/style/kibaos_theme.cc` (`AddKibaosColorMixer`). |
| Animation helpers | `ash/wm/window_animations.cc` (show/hide), `ash/wm/overview/scoped_overview_animation_settings.cc` (smoothness pattern). |
| Reduced motion | Confirmed in phase 7: `gfx::Animation::PrefersReducedMotion()` for the shell-wide setting and `::wm::WindowAnimationsDisabled(window)` for a single window, as `ash/wm/window_animations.cc` already uses. |
| Feature pattern | `BASE_FEATURE(kName, base::FEATURE_DISABLED_BY_DEFAULT);` in `ash/constants/ash_features.cc`, declared with `BASE_DECLARE_FEATURE` in `ash/constants/ash_features.h`. |

## 2. Phases

| # | Deliverable | Status |
| --- | --- | --- |
| 1 | `ash::liquid::LiquidPhysics` (slider slosh + spring helpers), no Views/Aura dependency, plus `kLiquidShell` | Done |
| 2 | `ash::LiquidSlider`: paint, pointer input, keyboard, accessibility; drop-in for the volume and brightness sliders | Done |
| 3 | `ash::liquid` corner paths (organic rounds, concentric radii), `LiquidGlassBackground`, and the tint seed and glass alpha prefs | Done |
| 4 | Top bar widget, its work-area inset, and `ControlCenterView` in a bubble anchored to it | Done |
| 5 | Remove the status area from the shelf layout behind the flag; restyle the shelf surfaces with the phase 3 glass | Done |
| 6 | Dynamic island widget, controller, event feed | Done |
| 7 | Window drag spring, open/minimise/close springs, frame restyle | Done |
| 8 | Polish: window header height and hairline outline, launcher glass, minute-aligned clock, media artwork, RTL, multi-display | Done |

## 3. Decisions and deviations

- **No unit-test file for phase 1.** The tree has no test target, so a
  `*_unittest.cc` would be dead code. The physics is pure C++ with a fixed time
  step, so it is verified by compiling `ash/style/liquid_physics.cc` with `g++`
  and stepping it in a harness outside the tree. When the tree gets test
  targets, the harness cases map directly onto gtest cases.
- **The slider keeps `views::Slider` as its model.** The value, the range, the
  accessible value and the `SliderListener` calls stay in the base class. The
  liquid handle position is a separate physical quantity drawn by the subclass;
  it follows the value, not the other way round, so keyboard and screen-reader
  changes animate the same way as a drag.
- **Mode damping is tuned to 0.3, not the brief's 0.04.** The lab-tank value
  gives a time constant of about 3.5 s, so a slosh would keep the widget
  animating for tens of seconds. The brief's own acceptance criterion (one
  visible slosh that decays in about a second) is the requirement, so mode 1 is
  set to about 0.5 s.
- **The forcing is clamped to an 18 DIP static tilt.** A click across the track
  accelerates the handle at about 12.5 g, which the unclamped formula turns into
  a tilt of over a thousand DIP. Clamping the forcing (and the mode
  displacement) keeps the simulation bounded; the drawn surface still uses the
  brief's `9 * tanh(eta / 9)` soft clamp.
- **The slider paints an explicit neck, not a goo filter.** The brief allows
  drawing the neck between the handle and the water when the blur plus
  alpha-threshold pass is too costly. Phase 2 takes the neck: it is one path
  instead of an offscreen layer, and it cannot keep the widget on the frame
  clock after the water is calm. The goo pass can replace it later without
  touching the input or the value model.
- **`views::Slider` gets one protected method, `SetValueForUser()`.** The
  volume, brightness and keyboard-brightness controllers ignore any change whose
  reason is `kByApi` (`unified_volume_slider_controller.cc`, and the same check
  in the other three sliders). A subclass that replaces the private pointer
  handlers cannot call `SetValueInternal(value, kByUser)`, so without this
  method the liquid sliders would paint but change nothing. The method is a
  one-line wrapper and changes no existing behaviour.
- **`LiquidSlider` derives `QuickSettingsSlider`, not `views::Slider`.** The
  Quick Settings style enum, the muted/radio colours and the volume
  announcement (`UpdateAccessibleValue`) all live there, and
  `UnifiedVolumeView::Update()` casts `slider()` to `QuickSettingsSlider*` to
  change the muted style. Keeping that base makes the swap in `CreateSlider()`
  a true drop-in with no cast changes in the callers.
- **The handle springs to the pointer, with no grab offset.** `Slider`
  remembers where inside the thumb the press landed (`PrepareForMove`) so a
  grab does not jump. That state is private, so `LiquidSlider` maps the pointer
  straight to a value; the handle spring then covers the jump. A press exactly
  on the thumb can therefore move the value by at most the offset between the
  two mappings inside the thumb, which the spring hides.
- **Keyboard and accessibility keep the `Slider` implementation.** They call
  `SetValueInternal()` with `kByUser` and move the value; `LiquidSlider` listens
  through `AnimationProgressed()` and moves the liquid target, so keys slosh
  the water exactly as a drag does. Only the pointer mapping is replaced.
- **Phase 3 corner shape: one constant, not the radius.** A KibaOS corner keeps
  its radius from the existing scale in `ash/style/kibaos_theme.h` (24 panels
  and windows, 20 cards and menus, 16 controls, 12 taskbar). The Liquid Shell
  look comes from the arc only: `kCornerControlFromCorner` pulls the Bézier
  control points to 0.25 of the radius from the corner point, where a quarter
  circle needs 0.4477. That makes a fuller corner with no visible corner point.
  It is one constant, so the shape can be tuned without touching a call site.
- **The glass background paints no blur.** The blur belongs to the window or
  widget that hosts the surface (`aura::kibaos::ApplySurfaceStyle`), so
  `LiquidGlassBackground` stays a `views::Background`: one path, no offscreen
  layer, no frame clock. This matches the dialogs, which already get their blur
  from their window and their color from the KibaOS mixer.
- **The tint seed is a palette index, not a color.** `kLiquidShellTintSeed`
  picks one of the eight KibaOS accent colors (`kibaos::AccentColors()`), so the
  glass can only take a hue that the design already owns. The seed replaces the
  surface hue and keeps the layer's alpha; `kLiquidShellGlassAlpha` replaces the
  alpha and keeps the hue. Their defaults (`-1` and `0`) mean "no tint" and "no
  override": with `kLiquidShell` off, `GetGlassSettings()` returns those
  defaults and no surface changes, which is why the prefs are registered even
  when the flag is off.
- **The content box limits the drawn slosh height.** The tube is 22 DIP in a 32 DIP
  content box, so only 5 DIP above the tube is inside the view, and the view
  clips paint outside its bounds. The physics soft-clamps the surface at 9 DIP,
  which is taller than that room. The painter therefore clamps every surface
  sample to the headroom above the tube (`tube_top - content.y()`), and lets a
  crest use the strip above the tube's flat top only, never the round caps. A
  hard slosh goes flat at the top of the content box; it does not draw outside
  the view. Droplets are held inside the content box the same way: the physics
  bounces them at 14 DIP above the centre line, which is above the view's top
  edge, so the painter also clamps each drop's centre by `kDropletRadius`.
- **Phase 4: the top bar is a widget in the shelf container.**
  `TopBarWidget` (`ash/system/top_bar/top_bar_widget.{h,cc}`) is 48 DIP tall,
  which is the shelf's clamshell height (`ShelfConfig::shelf_size()`), so the two
  strips share one rhythm. It is created by `Shelf::CreateShelfWidget()` when
  `kLiquidShell` is on and the root window belongs to the primary display, and
  destroyed in `Shelf::ShutdownShelfWidget()`. Other displays keep the stock
  layout until phase 8. Its glass comes from phase 3:
  `liquid::CreateLiquidGlassBackground()` with the card radius on the two lower
  corners only, because the bar meets the top edge of the screen.
- **Phase 4: the work area inset lives in `WorkAreaInsets`.** Windows must start
  below the bar, but the shelf's inset cannot carry it: the shelf is at the
  bottom. So `WorkAreaInsets` gets `top_bar_height()` / `SetTopBarHeight()`, and
  the height joins the accessibility panel and the docked magnifier in the top
  inset. The bar sets it when it is created and clears it in its destructor, so
  the inset exists exactly while the bar does; with the flag off, the bar does
  not exist and every value stays 0.
- **Phase 4: the control center reuses the Quick Settings sliders.**
  `ControlCenterView` hosts `UnifiedVolumeSliderController` / `UnifiedVolumeView`
  and `UnifiedBrightnessSliderController` / `UnifiedBrightnessView`, so the
  values, the icons, the mute handling and the screen-reader announcements stay
  the ones Ash already has, and behind `kLiquidShell` the slider in them is the
  phase 2 `LiquidSlider`. The panel is the only new surface: it paints the glass
  itself and the bubble is translucent, so the bubble adds only the arrow, the
  shadow and close-on-deactivate.
- **Phase 4: the bubble is created per open.** `ControlCenterBubble` is owned by
  the bar and exists only while the panel is open, so the sliders and the tray
  model cost nothing when the control center is shut. The bubble is deleted from
  its own `OnWidgetDestroying()`, which is why that method touches no member
  after it runs the owner's close callback.
- **Phase 4: fullscreen windows also start below the bar.** Real ChromeOS hides
  the shelf in fullscreen and gives the window the whole display. v1 keeps the
  bar visible and keeps the inset, so a fullscreen window stops at the bar. The
  hide-on-fullscreen rule belongs to the window-motion phase.
- **Phase 4 adds one string.** `IDS_ASH_LIQUID_CONTROL_CENTER` names the bar
  button and the panel title, so the shell does not invent user-visible text.
- **Phase 5: the status area keeps zero width, it is not deleted.** The status
  area widget must stay allocated: about eighty call sites read
  `status_area_widget()` without a null check (layout, focus, tray bubbles,
  locale, shutdown), so not creating it would be a tree-wide sweep with a crash
  at every missed spot. Instead `StatusAreaWidget::CalculateTargetBounds()` sets
  the main-axis size to 0 when the Liquid Shell owns the clock and the tray, so
  the hotseat and the app icons get the whole shelf width. The widget also leaves
  the focus order (`ShelfWidget::PostCreateShelf()`), so Tab does not reach a
  button that cannot be seen.
- **Phase 5: the removal only applies to a user session.** `IsStatusAreaInTopBar()`
  also checks `session_controller()->IsUserSessionBlocked()`, so the login and
  lock screens keep the shelf status area with the clock and the network
  controls, which the login shelf expects.
- **Phase 5: the shelf surfaces use the phase 3 glass.** The shelf background
  (`ShelfBackgroundView`) and the launcher pill (`HomeButton`) paint
  `liquid::CreateLiquidGlassBackground()` when `kLiquidShell` is on; the layer
  clip still does the shelf's corners, and the launcher keeps
  `ShelfConfig::control_border_radius()`. With the flag off both paint exactly as
  before.
- **Phase 5 gap (closed in phase 8f): the tray had no entry point.** The status
  area stopped showing, so quick settings, the notification center and the other
  tray bubbles could not be opened from the shell at all: the top bar only had
  the phase 4 panel with its volume and brightness sliders. The bar's button now
  opens the system tray itself; see phase 8f below. A keyboard accelerator that
  opens a tray bubble still anchors where the invisible status area is, which is
  a risk in section 4.
- **The top bar follows the session.** `TopBarWidget` is a `SessionObserver`:
  outside a user session (`SessionControllerImpl::IsUserSessionBlocked()`, which
  covers the login screen and the lock screen) it hides and sets its work-area
  inset to 0; in a user session it shows and sets the inset to `kTopBarHeight`.
  The check is the same one `StatusAreaWidget::IsStatusAreaInTopBar()` uses, so
  the bar and the shelf status area never show together.
- **Phase 7a: the drag lag is a layer transform, not a bounds change.**
  `WindowResizer::SetBoundsDuringResize()` puts the real bounds where the drag
  logic puts them and then sets `window->layer()->SetTransform()` to the trail
  offset. Snapping, hit testing, attached windows, tab dragging and every
  existing resizer path see the same bounds as before; only the picture trails.
  The offset is cleared in `EndLiquidDrag()`, called from
  `WindowResizer::OnDragCompleted()`, which the event handler runs for success,
  revert and a destroyed window alike. The resizer's own destructor must not
  touch the window there, because it can already be gone.
- **Phase 7a: a dropped resizer also clears the trail.** Not every drop goes
  through `OnDragCompleted()`: `PrepareForDrag()` resets the resizer when a
  pinch replaces a drag, `PrepareForPinch()` does the same, and
  `ResetWindowResizerForTesting()` drops it directly. All of those pass through
  `~ToplevelWindowEventHandler::ScopedWindowResizer()`, so that destructor calls
  the new `WindowResizer::ResetLiquidDrag()`, which puts the frame back at once.
  The call is a no-op after a completed drag, because the spring is already
  gone, so it cannot interrupt a running settle animation.
- **Phase 7a: only a caption drag trails.** Resize drags keep their edges under
  the pointer, and `details().window_component != HTCAPTION` skips the spring.
  Reduced motion and `WindowAnimationsDisabled()` skip it too, so the window
  stays exactly under the pointer in those modes.
- **Phase 7a: a fixed time step per drag update.**
  `kLiquidDragStepSeconds` is 1/60 s, stepped once per `SetBoundsDuringResize()`
  call. Pointer events arrive at 60 to 120 Hz, and a fixed step keeps the motion
  the same on both and the spring reproducible; the harness relies on it.
- **Phase 7a: the trail follows the pointer speed.** The target is
  `-speed * kTimeConstant` (0.05 s), clamped to 18 DIP, so a slow drag trails
  under 3 DIP and a flick trails at most 18 DIP. The clamp is applied to the
  target and again after each step, because a spring overshoots its target.
- **Phase 7a: the harness found one bug.** `SnapToRest()` set the position to
  zero but left the old target, so `IsAtRest()` stayed false and the next step
  pulled the window off the pointer again. The snap now clears the target first.
  The harness lives outside the tree at `/tmp/liquid_drag_harness.cc` (the tree
  has no test target) and runs with
  `g++ -std=c++17 -O2 -I. /tmp/liquid_drag_harness.cc ash/style/liquid_drag_spring.cc ash/style/liquid_physics.cc -o /tmp/liquid_drag && /tmp/liquid_drag`.
  All 14 checks pass.
- **Phase 7b: one spring for every window animation.**
  `liquid::SampleSpringCurve()` turns 700 / 0.9 into one value per display frame
  and `liquid::ScheduleSpringTransform()` / `ScheduleSpringOpacity()` play those
  values as a chain of linear `ui::LayerAnimationElement`s, so the compositor
  does the work and the UI thread does nothing per frame. Measured on this tree:
  the spring settles in about 0.23 s and overshoots by under 0.2% (peak 1.0015),
  not the 4.6% of the textbook formula, so the curve is clamped to 1 and stays
  monotonic. A surface never grows past its end and never steps backwards.
- **Phase 7b: open and close are a scale about the centre plus a fade.** The
  window starts at 0.92 and grows to 1, or the reverse, with opacity across the
  same curve. The hook is in `AnimateOnChildWindowVisibilityChanged()`, before
  the core default fade, because ui/wm would otherwise answer first for a window
  that only opted in to animations. `WINDOW_VISIBILITY_ANIMATION_TYPE_STEP_END`
  windows still appear at once, and a window that opted out of the transition
  keeps no animation.
- **Phase 7b: minimise and restore reuse their own start and end.**
  `AddLayerAnimationsForMinimize()` already works out the shelf target in parent
  coordinates; behind the flag those two transforms play on the spring instead
  of `CreateInterpolatedTransformElement()`. The quick opacity fade, the blending
  pause at 3/4 and the final identity reset stay exactly as they were.
- **Phase 7b: the drag settle is the same spring.** `EndLiquidDrag()` now hands
  the trailing transform to `ScheduleSpringTransform()` instead of a 120 ms
  `EASE_OUT`, so a window release and a window open move alike. The transform is
  copied before scheduling, because the scheduler moves the layer to its start
  value first and a reference into the layer would change under it.
- **Phase 7c: the frame radius comes from the KibaOS theme behind the flag.**
  `FrameViewAsh` still only fills `kWindowRoundedCornersKey` when the window has
  no radii of its own, so a PiP window keeps its own shape. With the flag on the
  value is `kibaos::WindowRoundedCorners()`; with it off it stays
  `chromeos::GetWindowRoundedCorners()`. Both are 24 DIP today, because
  `chromeos/ui` was already rounded to the KibaOS value; the change makes
  `ash/style/kibaos_theme.h` the one source of the number instead of a copy in
  `chromeos_ui_constants.h`.
- **Phase 7c: the frame colours are the base KibaOS glass.**
  `FrameViewAsh::UpdateDefaultFrameColors()` stops overriding the frame with the
  opaque dialog title bar colour behind the flag and asks the color provider for
  `ui::kColorFrameActive` and `ui::kColorFrameInactive` instead. The KibaOS mixer
  gives those ids the base surface colour with its alpha (0.88) baked in, so the
  header is a sheet of glass over the blurred desktop, and it leaves them alone
  for a user theme, so a theme still owns its frame. The stroke colour
  (`kColorAshWindowHeaderStrokeColor`, the theme hairline) already came from the
  mixer.
- **Phase 7c: no chromeos/ui change.** The frame still paints whatever colour it
  is handed; all of the new decision-making is in `ash/frame/frame_view_ash.cc`,
  so `chromeos/ui` never reads `ash::features`.
- **Phase 7b harness: 14 checks, all pass.** `SampleSpringCurve` is pure numbers,
  so it is checked like phase 1 and 7a: settle inside 0.1–1 s, first frame under
  0.5, last frame exactly 1, every frame in [0, 1], the curve never steps
  backwards, one value per frame, deterministic, a looser tolerance settles no
  later, a finer step agrees on the settle time, and a softer spring takes
  longer. The drag harness still passes too. Run with
  `g++ -std=c++17 -O2 -I. /tmp/liquid_motion_harness.cc ash/style/liquid_window_motion.cc ash/style/liquid_physics.cc -o /tmp/liquid_motion && /tmp/liquid_motion`.
- **RTL:** the canvas flip mirrors the tube, the water and the handle. The
  percentage text in the value bubble is drawn inside that flipped canvas, so it
  mirrors too. Text direction is part of phase 8; the bubble is the only text
  this view paints.
- **Static pass over all of phase 8 (no build was possible).** Every call the
  phase adds was checked against its declaration in this tree: the frame header
  height setter, the layer API the hairline uses, the glass background factory,
  the clock timer overload, the media artwork clip and its new setters, the RTL
  helpers and layout calls, the tray and shelf getters, the accessibility link
  setters and the focus cycler. Result: one GN dependency was missing and one
  include was unneeded, both fixed in the pass. No signature mismatch was left
  in the code. One API was not in that pass, and the first build found it: see
  the next bullet.
- **First build: `SkPath` has no drawing calls in this tree.** The build of
  `ash/style/liquid_corners.cc` stopped with `no member named 'lineTo' in
  'SkPath'` (and `moveTo`, `cubicTo`, `close`). Here the path is built with
  `SkPathBuilder` and moved into a path with `detach()`; `SkPath` keeps only the
  static factories such as `RRect` and `Make`. The sweep for this error class
  found every `SkPath` used as a builder in the flag-on code: `RoundedRectPath()`
  in `ash/style/liquid_corners.cc`, and the water clip plus the water and neck
  paths in `ash/style/liquid_slider.cc`. All of them now draw into an
  `SkPathBuilder`; the edit was made without a build here.
- **Skia and gfx audit before the second build (no build here).** Every Skia and
  gfx name that the flag-on code adds was checked against this tree. Skia: the
  code uses `SkPathBuilder` (`addRect`, `addRRect`, `moveTo`, `lineTo`, `quadTo`,
  `cubicTo`, `close`, `detach`), `SkPath` (default construction, and `SkPath::RRect`
  in the media view), `SkRRect::MakeRectXY`, `SkRect::MakeLTRB`, `SkColorSetA`,
  `SkColorGetA` and `SK_ColorTRANSPARENT`. Each of those is used on the same type
  elsewhere in this tree, so each one exists. gfx: each call was read in its own
  header here: `Canvas` (`Save`, `Restore`, `Translate`, `Scale`, `ClipPath`,
  `DrawPath`, `DrawRoundRect`, `DrawCircle`, `DrawStringRectWithFlags`,
  `GetStringWidth`, `TEXT_ALIGN_*`, `NO_SUBPIXEL_RENDERING`), `RectFToSkRect`,
  `ToEnclosingRect`, `Insets` (`VH`, `TLBR`, `set_top`), `RoundedCornersF` (`Set`,
  one radius and four), `RectF::CenterPoint`, `Tween` (`LINEAR`, `EASE_IN`,
  `EASE_IN_OUT`, `TransformValueBetween`), `Animation::PrefersReducedMotion`,
  `ALIGN_*`, the `FontList` constructor and `Font::Weight::MEDIUM`. The canvas of
  `ui::PaintRecorder` is a `gfx::Canvas`, so `DrawPath` there is the gfx call.
  Result: no Skia or gfx call of this class was missing, so this pass changed no
  code. Three Skia headers are absent in the workspace where this work is done,
  so the Skia evidence is usage elsewhere in the tree, not the header itself.
- **views, aura, cc and base audit before the second build.** Two calls the
  Liquid Shell adds do not exist as written, and both are fixed:
  - `views::Slider::GetThumbColor()`, `GetTroughColor()` and
    `UpdateAccessibleValue()` were private. `LiquidSlider` calls the base
    versions to paint the stock colours and to refresh the accessible value, so
    they are protected now. Overriding a private virtual was legal; the
    qualified base call was not.
  - `ash/wm/window_resizer.cc` included `ui/gfx/transform.h`, which does not
    exist in this tree. The header is `ui/gfx/geometry/transform.h`.
  Everything else was read against its declaration here: `views::Widget`
  (`Init(InitParams)`, `ShowInactive`, `Hide`, `SetBounds`, `GetCompositor`,
  `set_focus_on_creation`, `GetWindowBoundsInScreen`), `views::BoxLayout`
  (constructor, the two alignment setters, `SetFlexForView`), `views::Label`,
  `views::LabelButton` with its `PressedCallback(base::RepeatingClosure)`,
  `views::Background` (`Paint`, `OnViewThemeChanged`, `GetRoundedCornerRadii`),
  `views::View::SetClipPath` and `RemoveAllChildViews`, every
  `TrayBubbleView::InitParams` field used, the public static
  `TrayBackgroundView::InitializeBubbleAnimations`, `InitializeAndShowBubble`,
  `SetMaxHeight`, `SliderListener::SliderDragStarted` and `SliderDragEnded`,
  `ui::Compositor::AddAnimationObserver`, the layer animation element and
  sequence calls, `aura::Window::GetRootWindow`,
  `RootWindowController::GetRootWindow`, `WindowState::GetWindowRoundedCorners`,
  `WorkAreaInsets::ForWindow`, `Shelf::GetStatusAreaWidget`,
  `Shell::NotifyUserWorkAreaInsetsChanged`, `OneShotTimer::Start()` with a
  receiver and a method, the pref registry calls and `FindPreference`, and the
  implicit `ui::ColorVariant` constructors.
- **Second build: two name-lookup errors in the flag-on code.** The build of
  `ash/style/liquid_glass.cc` stopped at
  `called object type 'SkColor' ... is not a function`, and `liquid_slider.cc`
  at `'listener_' is a private member of 'views::Slider'` (8 errors).
  - The glass had `const SkColor color = color().ResolveToSkColor(...)`. A name
    is in scope from its declarator to the end of the statement, so the local
    hid `Background::color()` inside its own initializer. The local is now
    `resolved`. The sweep for this error class looks for a declared name that
    repeats at the start of its own initializer in every file this port touches;
    the glass was the only one.
  - `Slider` keeps `listener_` private and the two helpers that notify it,
    `OnSliderDragStarted()` and `OnSliderDragEnded()`, were private too.
    `LiquidSlider` now calls those helpers, so the pointer stays private, and
    the helpers sit in the protected block with the other three slider
    virtuals. The sweep for this error class read every `_` field that the
    added lines name: each one belongs to a Liquid Shell class, or is reached
    through a public or protected member of its base.
- **One owner for the thumb highlight.** `LiquidSlider::SetDragging()` called
  `SetHighlighted()`, and the four drag points also call
  `OnSliderDragStarted()` or `OnSliderDragEnded()`, which set the same highlight
  in `Slider`. So the highlight had two owners and was set twice per press.
  `SetDragging()` now only presses or releases the simulation and starts the
  frame observer; the base drag helpers own the highlight, as they do for
  `Slider`. The sweep for this error class read every `SetHighlighted()` call
  under `ash/`: the flag-on slider was the only one.
- **Headers and generated targets audit before the next build (no build here).**
  Every `#include` that the flag-on code adds was checked against this tree, and
  every generated name was checked against the file it is generated from. The
  check changed no code, because nothing was missing:
  - Includes: of the 108 `#include` lines the port adds, 96 name a file that
    exists here and 7 are the C++ standard headers. The last 5 are absent for a
    known reason, so each was traced to the target that makes it:
    `ash/strings/grit/ash_strings.h` and
    `ui/chromeos/styles/cros_tokens_color_mappings.h` are generated (see the two
    bullets below), and the three `third_party/skia` headers
    (`SkColor.h`, `SkPath.h`, `SkPathBuilder.h`) belong to `//skia`, which is not
    in this workspace.
  - Ash strings: `ash/strings/BUILD.gn` has `grit_strings("strings")` with
    `source = "../ash_strings.grd"` and `outputs = [ "grit/ash_strings.h" ]`,
    which is the exact include path the port uses. `component("ash")` deps on
    `//ash/strings`. Both new messages parse, are the only message with that
    name, and `IDS_ASH_LIQUID_ISLAND_VOLUME` has the one placeholder its
    `GetStringFUTF16()` call passes.
  - Cros tokens: `ui/chromeos/styles/BUILD.gn` names the target `cros_tokens`, and
    the `style_variable_generator` template adds the `cros_tokens_color_mappings`
    and `_generator` targets only when the caller sets `color_id_start_value`,
    which it does. So the `//ui/chromeos/styles:cros_tokens_color_mappings` dep in
    `component("ash")` is a real target, and the header lands at the include path
    the port uses. The port uses three tokens, `kCrosSysOnSurface`,
    `kCrosSysSurface` and `kCrosSysPrimary`; each one is already used by tree
    files that build today.
  - chromeos/ headers: all eight exist (`chromeos/ui/{base,frame,wm}`,
    `chromeos/ash/components/audio`, `chromeos/constants`). Each symbol the port
    takes from them is declared in the header its file includes:
    `chromeos::GetWindowRoundedCorners`, `CanPropertyEffectWindowRoundedCorners`,
    `kWindowStateTypeKey`, `CrasAudioHandler::Get`, `AddAudioObserver`,
    `RemoveAudioObserver`, `AudioObserver::OnOutputNodeVolumeChanged` and
    `GetPrimaryActiveOutputNode`. `ash/DEPS` allows `+chromeos/ui` and
    `+chromeos/ash/components/audio`.
  - BUILD.gn: every new file is in `component("ash")` sources (`kibaos_frame_border`,
    the eight `liquid_*`, `kibaos_theme`, the three `top_bar` and the three
    `dynamic_island` pairs), and `ui/aura/kibaos_window_effects` and
    `ui/compositor/layer_textured` are in their own targets. `component("ash")`
    already deps on every library whose header the port newly includes:
    `//skia`, `//cc/paint`, `//chromeos/ui/{base,frame,wm}`,
    `//chromeos/ash/components/audio`, `//components/prefs`,
    `//components/global_media_controls`, `//ui/{aura,compositor,display,gfx,wm}`,
    `//ui/chromeos/styles:cros_tokens_color_mappings` and `//ash/strings`.
- **Third build: two lookups in the flag-on code that the tree refuses.** The
  build stopped on `dynamic_island_widget.o`.
  - `dynamic_island_widget.h` declared `DynamicIslandModel::Observer` as a base
    while `DynamicIslandModel` was only forward declared, so the base was an
    incomplete type (5 errors, including two `override`s and two `AddObserver`
    calls that followed from it). The header now includes
    `ash/system/dynamic_island/dynamic_island_model.h`, which it needs for the
    base and for the inline `has_activity()` and `activity()` calls. The sweep
    for this error class read every base that the port names through another
    class: `CrasAudioHandler::AudioObserver` includes its class too, and every
    other such base is a plain namespace type.
  - `views::WidgetDelegateView()` and
    `WidgetDelegate::OwnedByWidgetPassKey()` are private, and only the classes
    in the friend lists of `ui/views/widget/widget_delegate.h` can call them.
    `TopBarView` and `IslandView` were nested classes, and a nested class does
    not inherit the access of its enclosing class, so being a friend of
    `TopBarWidget` would not have been enough either. Both classes now sit at
    `ash` namespace scope as `TopBarView` and `DynamicIslandView`, are
    forward declared next to the other `ash` names in `widget_delegate.h`, and
    are named in both friend lists there. The sweep for this error class read
    every `views::WidgetDelegateView` and `SetOwnedByWidget()` use in the port:
    these two files were the only ones.
- **Access audit of the whole flag-on code (no build here).** After the two
  widget delegate fixes, every base class, base member and constructor that the
  flag-on code names was read against its declaration in this tree, to find the
  same class of error: a member or constructor the tree refuses because it is
  private or protected. Result: no further refusal, so this pass changed no
  code. The method: for each class the port declares, list its bases and every
  call it makes to a base, then read the access level of that member.
  - `LiquidSlider` overrides private virtuals of `views::Slider` and
    `QuickSettingsSlider` (legal) and never calls those qualified. Its five
    qualified base calls, `UpdateAccessibleValue()`, `AnimationProgressed()`,
    `AnimationEnded()`, `GetThumbColor()` and `GetTroughColor()`, all resolve to
    the `protected:` block of `ui/views/controls/slider.h`. `SetValueForUser()`
    and `OnSliderDragStarted()`/`OnSliderDragEnded()` are in that block too, and
    `SetValueInternal()`, `MoveButtonTo()`, `PrepareForMove()`, `listener_` and
    `SetHighlighted()` are never named by the port.
  - `LiquidGlassBackground` uses `Background::set_color()` (protected, called
    from a subclass, which is the only place it is allowed) and `color()`
    (public). `Paint`, `OnViewThemeChanged` and `GetRoundedCornerRadii` are
    public virtuals with the signatures the subclass repeats.
  - `ControlCenterBubble`: all four `TrayBubbleView::Delegate` members it
    overrides are public virtuals, `InitializeBubbleAnimations()` is a public
    static on `TrayBackgroundView`, and `CreateBubble(TrayBubbleView*)` is the
    public overload in this tree.
  - `ControlCenterView`: `UnifiedVolumeSliderController::Delegate` declares
    `OnAudioSettingsButtonClicked()` public pure virtual; both controllers it
    builds have public constructors.
  - `KibaosFrameBorder`: `ui::LayerDelegate::OnPaintLayer()` and
    `OnDeviceScaleFactorChanged()` are public, and `ui::LayerTextured` has a
    public default constructor. Every `ui::Layer` call it makes is public.
  - `TopBarWidget` and `DynamicIslandWidget`: `SessionObserver`,
    `ui::CompositorAnimationObserver`, `views::WidgetObserver` and
    `CrasAudioHandler::AudioObserver` all declare their callbacks public. The
    tray calls `IsBubbleShown()`, `ShowBubble()` and `CloseBubble()` are public
    on `UnifiedSystemTray` and `TrayBackgroundView`, as are
    `Shelf::status_area_widget()` and `StatusAreaWidget::unified_system_tray()`.
  - `DynamicIslandView`: `views::WidgetDelegateView` and the pass key, fixed in
    the commit above. The other edits of the port, in `ash/frame`, `ash/shelf`,
    `ash/system/status_area_widget`, `ash/wm`, `ash/screen_util`,
    `ash/system/media`, `ash/system/unified/power_button` and the two
    `media_item_ui_*` files, only call public members of the classes they reach.
- **Callback types of the flag-on constructors.** `control_center_view.cc`
  built the brightness controller with `base::DoNothing()`, which returns a
  `DoNothingCallbackTag`, not the `views::Button::PressedCallback` the
  constructor takes. It now passes `views::Button::PressedCallback(on_close_)`,
  one of the three constructors of that class in `ui/views/controls/button/`
  `button.h`; the slider's button closes the panel, as the audio settings button
  already does, because the display detailed view is a later phase. A sweep of
  every flag-on file for callback
  arguments (`DoNothing`, `NullCallback`, `PressedCallback`, `RepeatingClosure`,
  `SetCallback`) found no other mismatch. The file includes
  `ui/views/controls/button/button.h` for the type it now names.
- **Same-scope name reuse in `window_resizer.cc`.** The fifth build stopped on
  `ash/wm/window_resizer.cc` with `redefinition of 'trailing' with a different
  type: 'const gfx::Transform' vs 'const bool'`. `EndLiquidDrag()` had a `bool`
  `trailing` (is the frame still off its bounds?) and a `gfx::Transform`
  `trailing` (the pose to spring back from). The transform is now
  `trailing_transform`, so the spring call gets the transform it declares and
  the early-out keeps its bool. The sweep for this error class read every
  two-space local declaration in all twelve flag-on `.cc` files and kept a
  scope stack over them: a name declared twice in one scope chain is an error.
  The one hit was this pair; every other repeated name sits in its own function
  or block, so it is allowed. No other same-scope reuse is left in the port.
- **Static pass over the three parts the build never reached: no hit.** The top
  bar (`ash/system/top_bar/top_bar_widget.*`, `control_center_bubble.*`,
  `control_center_view.*`) and the island
  (`ash/system/dynamic_island/dynamic_island_{widget,model,controller}.*`) were
  read call by call against the declaration in this tree. The result is no
  mismatch, so this pass changes no code. What was checked, and what the tree
  says:
  - `views::Widget::InitParams` takes `(Ownership, Type)`; `parent` is
    `gfx::NativeView`, which is `aura::Window*` here because `USE_AURA=1`, so
    passing `container` is exact. `delegate` is a `raw_ptr<WidgetDelegate>`;
    `name`, `opacity` (`WindowOpacity::kTranslucent`) and the rest of the fields
    used exist. `Init(InitParams)`, `SetBounds`, `ShowInactive`, `Hide`,
    `IsVisible`, `GetCompositor`, `GetNativeWindow`, `set_focus_on_creation` and
    `Close` are all public.
  - `SetOwnedByWidget()` is public in `WidgetDelegate`, but its
    `OwnedByWidgetPassKey` constructor is private, and
    `views::WidgetDelegateView`'s own constructor is private too. `TopBarView`
    and `DynamicIslandView` are therefore in both friend lists of
    `ui/views/widget/widget_delegate.h`, which is why the class has to sit at
    namespace scope: a nested class would not inherit that access.
  - `TrayBubbleView`: every `InitParams` field the bubble sets exists, including
    `translucent`, `has_shadow` and `corner_radius`; `SetMaxHeight`,
    `ResetDelegate`, `InitializeAndShowBubble` and the four `Delegate` overrides
    match. `CreateBubble(TrayBubbleView*)` resolves to
    `BubbleDialogDelegateView::CreateBubble` and returns `Widget*`, the same call
    `unified_system_tray_bubble.cc` makes.
  - `views::View::AddChildView(unique_ptr<T>)` returns `T*` and checks
    `CHECK_CLASS_HAS_METADATA(T)`, so every type handed to it must have
    metadata: `views::View`, `views::Label`, `views::LabelButton`,
    `UnifiedSliderView` and `ControlCenterView` all do.
    `SetLayoutManager()` returns the layout pointer in this tree, so the
    `views::BoxLayout* layout = SetLayoutManager(...)` form is valid.
  - `views::LabelButton` takes a `PressedCallback`, and the constructor from
    `base::RepeatingClosure` is not explicit, so `base::BindRepeating` from the
    bar button converts. `base::Unretained` accepts a `raw_ptr`, which is the
    form the bar uses.
  - The island's compositor observer implements both pure virtuals of
    `ui::CompositorAnimationObserver`. `DynamicIslandController` is concrete,
    because no `CrasAudioHandler::AudioObserver` method is pure.
  - `WorkAreaInsets::ForWindow` / `SetTopBarHeight`, `Shelf::ForWindow` and the
    public `status_area_widget()`, `StatusAreaWidget::unified_system_tray()`,
    `UnifiedSystemTray::IsBubbleShown` / `ShowBubble` and
    `TrayBackgroundView::CloseBubble`, `FocusCycler::AddWidget` /
    `RemoveWidget`, `SessionControllerImpl::IsUserSessionBlocked`,
    `Shell::Get` / `HasInstance` / `GetContainer` / `focus_cycler` are all public
    and take the types passed.
  - Generated names were traced to their source, because the headers are
    written at build time: `IDS_ASH_LIQUID_CONTROL_CENTER` and
    `IDS_ASH_LIQUID_ISLAND_VOLUME` are in `ash/ash_strings.grd` (the volume one
    has the single `$1` that the one-argument `GetStringFUTF16` fills), and
    `cros_tokens::kCrosSysOnSurface` is already used by more than a hundred
    files that build today.
- **Static pass over the six flag-on files the build never reached: one hit, a
  missing hiding scope.** `style/liquid_layer_animation.*`,
  `wm/window_animations.*`, `frame/kibaos_frame_border.*`,
  `shelf/home_button.*`, `shelf/shelf_widget.*` and
  `app_list/views/app_list_bubble_view.*` were read call by call against the
  declarations in this tree. One hit: the hide path of
  `AnimateShowHideWindow_Liquid()` scheduled its springs and then told the layer
  to hide with no `::wm::ScopedHidingAnimationSettings` around it. The stock
  hide in `ui/wm/core/window_animations.cc` always takes that scope, because its
  observer detaches the window's layers and so keeps the animation on screen
  after the hide; without it the layer leaves the tree at once and the spring is
  never seen. The hide branch now takes the same scope. What else was checked,
  and what the tree says:
  - `liquid::ScheduleSpringTransform` and `ScheduleSpringOpacity` take
    `(ui::Layer*, const gfx::Transform&, const gfx::Transform&)` and
    `(ui::Layer*, float, float)`, and `kWindowAnimation_HideOpacity` /
    `kWindowAnimation_ShowOpacity` are `const float`, so both calls bind
    exactly. `SpringCurve` comes from `ash/style/liquid_window_motion.h` and has
    the `values` vector, `seconds` and `empty()` the sampler uses.
  - `gfx::Tween::TransformValueBetween(double, const Transform&,
    const Transform&)` returns `gfx::Transform`, and `CreateTransformElement`
    and `CreateOpacityElement` both take `(value, base::TimeDelta)`.
    `LayerAnimationSequence::AddElement` takes a `unique_ptr`, `set_tween_type`
    is public, and `LayerAnimator::ScheduleAnimation(sequence)` is exact: a
    sequence scheduled while the animator runs joins its queue, so the stock
    tail of `AddLayerAnimationsForMinimize()` (the short fade and the identity
    reset) runs after the spring, not over it.
  - `WINDOW_VISIBILITY_ANIMATION_TYPE_STEP_END` is declared in
    `ash/public/cpp/window_animation_types.h`, and `::wm::ANIMATE_SHOW` /
    `ANIMATE_HIDE` in `ui/wm/core/window_properties.h`. The file includes both.
  - `KibaosFrameBorder`: `ui::LayerTextured` has a public default constructor,
    and `set_delegate`, `Layer::SetName`, `SchedulePaint`, `SetBounds`,
    `SetVisible`, `Add`, `StackAtTop`, `Remove` and `parent()` are all public.
    `ui::LayerDelegate::OnPaintLayer(const ui::PaintContext&)` and
    `OnDeviceScaleFactorChanged(float, float)` are the virtuals it overrides.
    `WindowState::GetWindowRoundedCorners()` is public,
    `chromeos::CanPropertyEffectWindowRoundedCorners` and
    `chromeos::kWindowStateTypeKey` are in the headers it includes, and the
    four-argument `OnWindowBoundsChanged` is the shape `aura::WindowObserver`
    declares here. `kibaos::kHairline` is an `inline constexpr SkColor` in
    `ash/style/kibaos_theme.h`, and `CircleRoundedRectPath(RectF,
    RoundedCornersF)` is declared in `ash/style/liquid_corners.h`.
  - `liquid::CreateLiquidGlassBackground` has both the `(ui::ColorVariant,
    const gfx::RoundedCornersF&)` and the `(ui::ColorVariant, float)` overload,
    and `ui::ColorVariant` converts implicitly from `SkColor` and from
    `ui::ColorId`. So the shelf and the launcher (`SkColor`), the home button
    (`ui::ColorId`) and `ShelfConfig::control_border_radius()` (an `int` to
    `float`, with `RoundedCornersF(float)` explicit) each pick one overload with
    no ambiguity.
  - Every new source is listed in `ash/BUILD.gn`:
    `style/liquid_layer_animation.{cc,h}`, `style/liquid_window_motion.{cc,h}`,
    `style/liquid_corners.{cc,h}` and `frame/kibaos_frame_border.{cc,h}`.
- **The top bar takes pane focus when the focus cycle reaches it.** `FocusCycler`
  asks an `AccessiblePaneView` for the widgets it holds, and the bar's view was
  a plain `views::WidgetDelegateView`, so the widget had no pane at all. The
  cycle therefore activated the bar and stopped there: `RestoreFocusedView()`
  found no stored view, the bar had no `SetPaneFocusAndFocusDefault()` hook, and
  nothing was focused, so Tab did not land on a control and was not held inside
  the bar. `TopBarView` is now `views::AccessiblePaneView` + `views::WidgetDelegate`,
  the same pair `StatusAreaWidgetDelegate` uses, with `GetContentsView()`
  returning the view itself and both `GetWidget()` overloads returning
  `View::GetWidget()` because the two bases declare that name. `TopBarWidget`
  overrides `OnNativeWidgetActivationChanged()` and calls
  `SetPaneFocusAndFocusDefault()` when it becomes active, which is the hook
  `StatusAreaWidget` and `ShelfNavigationWidget` already use. The cycle now
  lands on the Control Center button and Tab stays inside the bar. Escape
  removes pane focus and leaves the widget active, because the bar does not set
  `set_allow_deactivate_on_esc(true)` the way the status area does.
- **The dropped-drag reset reaches the inner resizer.** `DragWindowResizer::Drag()`
  forwards to `next_window_resizer_`, so `SetBoundsDuringResize()`, and with it
  the Liquid Shell trailing spring, runs on the inner resizer. `ScopedWindowResizer`
  holds the outer one, so the `ResetLiquidDrag()` added in phase 5 cleared nothing
  on the three paths that drop a resizer without `OnDragCompleted()`: the pinch
  reset at `toplevel_window_event_handler.cc:853`, the reinitialisation in
  `PrepareForDrag()` at line 953, and `ResetWindowResizerForTesting()`. A window
  could keep a translation of up to `DragSpring::kMaxTrail` (18 DIP).
  `WindowResizer::ResetLiquidDrag()` is now virtual, and `DragWindowResizer`
  overrides it to reset itself and then `next_window_resizer_`. The sweep for
  this class read every `WindowResizer` member in this tree that holds a second
  resizer: `DragWindowResizer::next_window_resizer_` is the only one, because
  `TabletModeWindowResizer` holds a delegate and the rest are leaves.
- **The sweep for resizers dropped without `OnDragCompleted()`.** Three owners
  exist in this tree; the handler, `MultiWindowResizeController` and the PiP and
  tablet resizers it builds.
  - `ToplevelWindowEventHandler`: its three resets (the pinch reset, the
    reinitialisation in `PrepareForDrag()` and `ResetWindowResizerForTesting()`)
    and its own destructor all destroy a `ScopedWindowResizer`, which now calls
    the virtual `ResetLiquidDrag()`, and `DragWindowResizer` forwards it to the
    inner resizer. Covered.
  - `MultiWindowResizeController`: it owns a `WorkspaceWindowResizer` directly
    and dropped it in `CompleteResize()` and `CancelResize()` without the
    notification the handler sends. Both sites now call `OnDragCompleted()`
    first. No trail exists on this path today, because the drag details use
    `HTRIGHT` or `HTBOTTOM` and `MaybeApplyLiquidDrag()` only acts on
    `HTCAPTION`; the call closes the path rather than fixing a visible offset.
  - PiP: `CreateWindowResizer()` always wraps `PipWindowResizer` in a
    `DragWindowResizer`, and that decorator now forwards the reset, so the
    trail on the PiP resizer is reached.
  - Tablet mode: `TabletModeWindowResizer::Drag()` sets the window bounds
    through its delegate with `SetBounds()`, never through
    `SetBoundsDuringResize()`, so it never creates a trail.
    `TabletModeFloatWindowResizer` does create one, but it is created through
    `CreateWindowResizer()` and owned by the handler, so the reset reaches it.
  The sweep listed every `SetBoundsDuringResize()` caller (PiP, tablet float,
  workspace, default), every owner of a `unique_ptr<WindowResizer>` and every
  `reset()` on such a pointer, in the whole tree. No other drop path exists.
- **Phase 6: the island is a widget that resizes itself.** `DynamicIslandWidget`
  sits at the top centre, inside the 48 DIP bar (`kIslandTopMargin` 8, compact
  168x24, open 360x32). It changes its own bounds instead of drawing a wide
  transparent frame, so the strip around the pill still takes clicks and the
  bar's middle is not dead. The radius is always half the height, so the pill
  stays round at every size, and the glass comes from the phase 3 helper.
- **Phase 6: the motion is the phase 1 spring, stepped on the compositor.**
  `ui::CompositorAnimationObserver` gives the frame time, `SpringResponse()`
  gives the curve (standard spatial, 700 / 0.9), and the response is clamped to
  1 so a small overshoot cannot open the pill wider than its open size. The
  observer runs only while the island moves. `PrefersReducedMotion()` snaps.
- **Phase 6: the model owns the timer, not the widget.** `DynamicIslandModel`
  keeps one activity and a one-shot timer, so an activity has the same life
  whether or not the island is on screen, and a new activity replaces the old
  one and restarts the timer. That makes a volume drag read as one activity.
  The feed is public: any source calls `model()->ShowActivity()`.
- **Phase 6: the first feed is the output volume.**
  `DynamicIslandController` observes `CrasAudioHandler` and shows the new level
  for two seconds, only for `GetPrimaryActiveOutputNode()`. It is the one
  system change a user makes often and cannot see anywhere else now that the
  status area left the shelf. Mute has no activity yet.
- **Phase 6: the compact pill is always visible in a user session.** The island
  is part of the bar's look, like a notch, so it rests as a bare pill rather
  than disappearing; only a session change hides it. Outside a user session the
  island hides with the bar, and a hidden island also drops its activity.
- **Island and top bar: primary display only in v1**, as the brief allows.

- **Phase 8a: the 48 DIP header needs no chromeos/ui change.**
  `FrameHeader::SetHeaderHeightForPainting()` already exists, and
  `LayoutHeaderInternal()` grows the caption button container to
  `painted_height_` when that is larger than the layout size ("Ensure buttons
  fill custom header height if larger than standard size").
  `LayoutHeader()` then reads the grown container back into `painted_height_`,
  so one write from `FrameViewAsh` is a fixpoint: the first layout makes the
  container 48 DIP tall and every later layout finds it already there.
  `HeaderView::GetPreferredHeight()` returns the painted height, so the client
  area and the title move with it, and ash passes the number: `chromeos/ui`
  still reads no flag.
- **Phase 8a: the hairline is a child layer of the window layer.** Nothing
  clips an app window's layer to a rounded shape in this tree, and the frame
  only owns the header strip, so a 1 DIP outline around the whole window cannot
  be a frame paint. It is a `ui::LayerTextured` child of `widget_->GetLayer()`,
  stacked on top, painted as one stroked `liquid::CircleRoundedRectPath()`
  inset by half a DIP. It takes its radii from
  `WindowState::GetWindowRoundedCorners()`, the same call the frame view uses,
  and only the top two corners are round because only the header paints
  corners. A maximized or fullscreen window reports zero radii, so the outline
  hides itself.
- **Phase 8a: no mask layer on windows.** Organic corners on a window would
  need a `ui::Layer` mask the size of the window, rebuilt on every resize, to
  change one corner by about a pixel. That is out of the port. A window keeps
  the circular radius from `kibaos::WindowRoundedCorners()`, and the outline
  uses `liquid::CircleRoundedRectPath()` so it sits exactly on the header's
  circular corner. Organic corners stay where Ash paints them: the bar, the
  shelf, the island, cards, dialogs and the launcher, which already call
  `liquid::OrganicRoundedRectPath()`.
- **Phase 8b (launcher): the bubble takes the shell glass.**
  `AppListBubbleView` filled itself with `kCrosSysSystemBaseElevated`, a solid
  card colour from the old shell. Behind the flag it asks for
  `liquid::CreateLiquidGlassBackground(kColorAshKibaosDialogBackgroundColor)`
  with square radii, the same call and the same shape as the shelf background:
  the launcher's own layer clip still rounds the bubble and carries the blur.
  That radius was already `kBubbleCornerRadius`, which is
  `kibaos::kPanelCornerRadius` (24), so no number moved.
- **Phase 8b (timer): the bar clock runs on the minute.** The timer was a 30 s
  repeat, so the label could change up to half a minute after the minute turned,
  and the error stayed where it was. It is a one-shot timer now: every fire
  repaints the label and restarts for the time left in the current minute
  (`DelayToNextClockMinute()`), so the change lands on the minute. The delay is
  taken from `base::Time::Now()` again on every fire, so a time zone change, a
  manual clock change or a resume from sleep is followed at the next tick. The
  text still comes from `base::TimeFormatTimeOfDay()`, which prints hours and
  minutes only.
- **Phase 8b (launcher): the fullscreen launcher takes no background.**
  `AppListView` paints nothing of its own; it is transparent over the
  wallpaper. Its bounds already come from the display work area, which phase 4
  shrank by the bar height, so the grid cannot run under the bar. Only the
  bubble is a surface Ash paints, so only the bubble changed.
- **Phase 8e (multi-display): every display gets a bar and an island.** The
  shelf built them only when its display was the primary one. Phase 5 had
  already taken the status area off the shelf on every display, so a secondary
  display had no clock and no tray at all. `Shelf` still owns one of each, and
  it no longer looks at the display id, because every widget it makes is built
  from that shelf's own container: the bar takes
  `root_window_->GetBoundsInRootWindow()` for its width and
  `WorkAreaInsets::ForWindow(root_window_)` for its inset, and the island
  centres itself in its own root window. Two displays therefore get two bars,
  two work-area insets and two islands, and a volume change shows on both,
  because each controller observes the audio handler.
- **Phase 8f (tray entry): the bar button is the one path to the system tray.**
  The tray (`UnifiedSystemTray`, quick settings) stayed alive inside the status
  area widget that phase 5 took off the shelf, so nothing in the shell could
  open it. `TopBarWidget::ToggleControlCenter()` now asks the shelf's
  `UnifiedSystemTray` to show or close its bubble; the bar builds no tray of its
  own, so `UnifiedSystemTrayBubble`, its event filter, its detailed views and
  its accessibility all run unchanged and there is exactly one tray.
  `HideControlCenter()` runs before the tray opens, so the panel and the tray
  are never on screen together. The phase 4 panel stays as the fallback:
  `UnifiedSystemTray::ShowBubbleInternal()` returns early in kiosk app mode,
  where the button would otherwise do nothing.
- **Phase 8h (focus cycle): the bar joins the cycle while it shows.**
  `ShelfWidget::PostCreateShelf()` stopped adding the status area once it moved
  to the top bar, and nothing added the bar, so Tab left the shelf group and the
  bar was unreachable. `TopBarWidget::UpdateForSessionState()` now calls
  `SetInFocusCycle(visible)`: it adds the bar to `Shell::Get()->focus_cycler()`
  when the bar shows and removes it when the bar hides. `in_focus_cycle_`
  tracks that state because `FocusCycler::AddWidget()` CHECKs against a second
  add. The destructor leaves the cycle too. `RootWindowController::Init()` calls
  `ShelfWidget::PostCreateShelf()` before `InitLayoutManagers()` creates the
  shelf widget, so the shelf's own widgets enter the cycler first and the bar
  is appended last. That is exactly the slot the status area held, so Tab order
  is unchanged: shelf navigation, desk button, hotseat, then the bar. The login
  screen never adds it, because the bar hides there.
- **Phase 8g (a11y links): the shelf points at the bar, not at the invisible
  status area.** `ScrollableShelfView::UpdateAccessiblePreviousAndNextFocus()`
  and the hidden-hotseat branch of `DragHandle` both set their next focus to the
  status area widget, which phase 5 took off the shelf and which stays
  invisible in a user session. Both now point at `Shelf::top_bar_widget()` and
  fall back to the status area when there is no bar, so a flag-off build keeps
  the old link. The code reads no flag: the bar only exists behind
  `kLiquidShell`, so its presence is the gate. `LoginShelfView` keeps pointing
  at the status area, which is right there: the bar hides outside a user
  session and the login shelf shows the status area itself.
- **Phase 8f (tray entry): the button keeps its name.** It still reads "Control
  center" and still carries that accessible name, because in this shell the
  control center *is* the tray. A second label would make one button look like
  two.
- **Phase 8d (RTL): the bar and the control center follow the text direction.**
  `views::BoxLayout` in this tree has no direction handling at all (no `IsRTL`
  anywhere under `ui/views/layout/`), so it places its first child at the
  physical left, always. The bar now adds its children in a direction-dependent
  order: clock, spacer, button when the UI runs left to right, and button,
  spacer, clock when it runs right to left, so the clock stays on the start edge.
  The control center title asks for `gfx::ALIGN_RIGHT` in a right-to-left UI,
  because a label's alignment is a physical edge and not a start edge. The rest
  of the shell is already neutral: the island is centred, the hairline, the
  glass fills and the shelf corners are symmetric, and `LiquidSlider` already
  flips its canvas.
- **Phase 8c (media artwork): Ash sets the radius, the component keeps its
  default.** The album art in the quick settings media view is a 74 DIP square
  clipped at `kDefaultArtworkCornerRadius` (12). That constant lives in
  `components/`, which must not read `ash::features`, so the view gained the
  data it needs instead of a flag: `MediaItemUIDetailedView::SetArtworkCornerRadius()`
  stores a radius and re-clips the art when it changes, and
  `MediaItemUIView::SetArtworkCornerRadius()` passes it on. The default is still
  12, so every other platform and every flag-off build paints what it painted
  before. `QuickSettingsMediaView::ShowItem()` sets
  `kibaos::kControlCornerRadius` (16) behind the flag, so the art matches the
  controls next to it.
- **Phase 8c (media artwork): the clip is applied in one place.** The radius was
  written into `UpdateWithMediaArtwork()` as a literal. That call still clips,
  but through `UpdateArtworkClipPath()`, so the setter and the first artwork
  cannot drift apart.
- **The clock widget called two APIs that this tree does not have.** The first
  real build stopped at `lumen/kibaos_widgets.cc`, before any Liquid Shell file.
  `base::RepeatingTimer::Start()` has two shapes: a bound `RepeatingClosure`, and
  `(location, delay, Receiver*, void (Receiver::*)())`. The clock passed
  `base::Unretained(this)` in the receiver slot, which no overload accepts, so
  it now passes `this`, as the timer's own comment and every other caller in
  the tree do. `gfx::Rect` has `x()`, `y()`, `right()` and `bottom()`, but no
  `top()`, so the placement uses `area.y()`. Neither line touches the flag: the
  clock widget is not part of the port, and both spellings build the same way
  whether `kLiquidShell` is on or off. The sweep for this class read every
  `Start(` call on a `base::RepeatingTimer` in `lumen/` (no other caller uses
  the receiver form wrongly) and every `gfx::Rect` accessor in `lumen/` and the
  Liquid Shell files under `ash/` (the one remaining `rect.top()` in the tree,
  in `ash/style/rounded_rect_cutout_path_builder.cc`, is an `SkRect`).
- **The shell delegate named eight base classes it never included.**
  `lumen_shell_delegate.cc` defines delegates that derive from
  `GameDashboardDelegate`, `AcceleratorPrefsDelegate`, `AccessibilityDelegate`,
  `ClipboardHistoryControllerDelegate`, `FocusModeDelegate`,
  `UserEducationDelegate`, `SavedDeskDelegate` and
  `BackGestureContextualNudgeDelegate`, but `ash/shell_delegate.h` only forward
  declares those types. A forward declaration is enough for the factory
  signature and not for the definition, so each of the eight now includes the
  header that defines it.
- **The same file also held nine incomplete types by value.** A `nullptr` or an
  empty body still instantiates the destructor, and a by-value parameter still
  instantiates the copy, so the type must be complete wherever it is handed over.
  The affected returns and parameters were `std::unique_ptr<
  AccessibilityPrefsCustomAssociator>`, `std::unique_ptr<YouTubeMusicClient>`,
  `std::unique_ptr<MediaItemUIDeviceSelector>`, `std::unique_ptr<MediaItemUIFooter>`,
  `std::optional<gfx::ImageSkia>`, `std::unique_ptr<DeskTemplate>`,
  `std::unique_ptr<app_restore::AppLaunchInfo>` (through the tasks and saved desk
  callbacks) and `ui::ElementContext`. The headers that define them are now
  included, so `is_complete`, `sizeof` and the deleters all see a real type.
- **What the declaration check of `lumen/` found correct.** Every override in
  `lumen_shell_delegate.cc` matches its interface, and every pure virtual of
  `ash::ShellDelegate` is overridden or has a default. `google_apis::ApiErrorCode`
  is an unscoped enum, so `OTHER_ERROR` converts to the `std::optional` the
  tasks callbacks take. `dbus::Signal` and `dbus::Response` are defined in
  `dbus/message.h`; there is no `dbus/signal.h` or `dbus/response.h` in this
  tree, so the client keeps the includes it had. Ozone
  (`InitParams::single_process`, `InitializeForUI/GPU`), GL
  (`InitializeGLOneOff(gl::GpuPreference::kDefault)`), the IME initialisers,
  `ui::TestContextFactories(bool, bool)`, `keyboard::TestKeyboardUIFactory(nullptr)`,
  `ShellInitParams` fields, `Shell::CreateInstance/DeleteInstance/GetContainer`,
  `PrefServiceFactory`, `PrefRegistrySimple`, `InMemoryPrefStore`,
  `InitParams` enums (`CLIENT_OWNS_WIDGET`, `TYPE_WINDOW_FRAMELESS`,
  `WindowOpacity::kTranslucent`, `ShadowType::kNone`, `Activatable::kNo`),
  `views::CreateRoundedRectBackground(ui::ColorVariant, float)`,
  `FontList::DeriveWithSizeDelta`, `base::TimeFormatTimeOfDay/ShortDate`,
  `aura::ScreenOzone()`, `ViewsDelegate` (no pure virtuals),
  `Environment::GetVar` (returns `std::optional<std::string>`) and
  `PowerMonitor::Initialize(unique_ptr<PowerMonitorSource>)` are all present
  with the shapes lumen uses.
- **How far the check reaches.** No build ran: `gn`, `ninja` and `clang` are
  absent and `out/fast/gen` does not exist, so `g++ -fsyntax-only` stops on the
  generated flags headers (`base/tracing_buildflags.h`,
  `build/chromeos_buildflags.h`). The includes that a script still cannot find
  are exactly those generated files plus two mojom headers, which the build
  emits. The two new dependency edges (`//ash` already covers the focus mode
  client and the media item views) come through targets `lumen` already depends
  on; `BUILD.gn` was left alone because a wrong label breaks `gn gen` harder
  than a missing header breaks a compile.

- **The build's first real error: `mojo::Remote<recording::mojom::RecordingService>`
  needs the mojom header.** `ash/public/cpp/capture_mode/capture_mode_delegate.h`
  only forward-declares that interface, and `mojo::Remote<T>::get()` reads
  `T::Proxy_`, so `lumen/lumen_shell_delegate.cc` now includes
  `chromeos/ash/services/recording/public/mojom/recording_service.mojom.h`.
  The `lumen_shell_delegate` target gained the matching dep,
  `//chromeos/ash/services/recording/public/mojom`; that label is the
  `mojom("mojom")` target in the directory's own BUILD.gn, so `gn gen` stays
  valid. This was the only `mojo::Remote` in `lumen/`. The
  `mojo::PendingReceiver` parameters (`media::mojom::AudioStreamFactory`,
  `video_capture::mojom::VideoSourceProvider`,
  `multidevice_setup::mojom::MultiDeviceSetup`) do not read the interface's
  members, so they need no complete type. The four `base class has incomplete
  type` errors for the clipboard, game dashboard, accelerator prefs and
  accessibility delegates are already fixed in `189e4de4f7`; that log predates
  the commit (it puts `LaunchRecordingService` on line 84, the committed file
  has it on line 100, the 16 added includes).

- **Sweep of `lumen/` for by-value, `mojo::Remote` and base-class types that
  are only forward-declared: no new hits.** Every file in `lumen/` was read. A
  script matched each base class against the headers that define it; the two
  matches were false positives (`SystemSoundsDelegate`, whose definition is in
  the `chromeos/ash/components/audio` header the file includes, and the nested
  `AssistantClient::Observer`, defined in the included
  `kibaos_assistant_client.h`). `mojo::Remote` appears once, for
  `recording::mojom::RecordingService`, fixed in `7e83bbef46`. The by-value
  types come from headers the files include directly:
  `VideoConferenceMediaUsageStatus` and `VideoConferenceMediaDevice`
  (`video_conference_common.h`), the two capture-mode search enums
  (`capture_mode_metrics.h`), `user_education::TutorialDescription`,
  `ui::ElementContext`, `ScannerFeedbackInfo`, `aura::kibaos::SurfaceStyle`,
  `dbus::Bus::Options`, `logging::LoggingSettings`, `ui::TestContextFactories`,
  `PrefServiceFactory` and `views::Widget::InitParams`. `apps::LaunchSource` is
  only an opaque `enum class` in `ash/user_education/user_education_delegate.h`,
  but a scoped opaque enum has a known size and `g++ -std=c++20 -fsyntax-only`
  accepts one as a by-value parameter and return, so it needs no include.
  `mojo::PendingReceiver<T>` never reads `T` (checked in
  `mojo/public/cpp/bindings/pending_receiver.h`), so the media stream factory,
  video source provider and MultiDeviceSetup parameters stay as declarations.
  A forward-declared `unique_ptr` or `scoped_refptr` member needs the full type
  only where its destructor is written, and every owner here declares the
  destructor in the header and defines it in the `.cc` that includes the type.
  The build also compiled every other `lumen/` source before it stopped on
  `lumen_shell_delegate.cc`.

- **Sweep of the Ash port for by-value, `mojo::Remote` and base-class types that
  are only forward-declared: no hits.** The sweep covered the 50 `.cc`/`.h`
  files the port touched. A script matched every base class to the header that
  defines it and reported the ones the file does not include, directly or
  through one included header. Its single match,
  `media_message_center::MediaNotificationView`, was a false positive:
  `media_item_ui_detailed_view.h` includes
  `components/media_message_center/media_notification_view.h`, and the script's
  class pattern does not match the `COMPONENT_EXPORT(...)` macro. `mojo::`
  appears nowhere in the touched files. Every type a new header holds by value
  is complete there (`gfx::RectF`, `gfx::RoundedCornersF`, `ui::ColorVariant`,
  `SkColor`, `SkPath`, `GlassSettings`, `liquid::LiquidPhysics`,
  `base::TimeTicks`, `base::RepeatingClosure`, `gfx::Point`). Every type held by
  pointer or by `unique_ptr`/`scoped_refptr` with only a forward declaration
  (`TopBarWidget`, `DynamicIslandController`, `KibaosFrameBorder`,
  `UnifiedSystemTrayModel`, `UnifiedVolumeSliderController`,
  `UnifiedBrightnessSliderController`, `ControlCenterBubble`,
  `DynamicIslandWidget`, `views::Widget`, `ui::Layer`) gets its defining header
  in the `.cc` that writes the destructor (`shelf.cc`, `control_center_view.cc`,
  `top_bar_widget.cc`, `dynamic_island_controller.cc`, `frame_view_ash.cc`), and
  `ash/wm/window_resizer.h` includes `ash/style/liquid_drag_spring.h` itself.
  `gfx::Tween` and `cc::PaintFlags` are complete through headers the files
  already include. The earlier build compiled these sources before it stopped on
  `lumen_shell_delegate.cc`.

- **Start-up crash: `PowerStatus` was created before any power client existed.**
  The first run of the linked binary stopped with SIGSEGV in
  `ash::PowerStatus::PowerStatus()`, reached from `ash::Shell::Shell()` through
  `ash::Shell::CreateInstance()`. That constructor calls
  `chromeos::PowerManagerClient::Get()->AddObserver(this)`, and `Get()` returned
  null: Chrome's browser process used to create and initialise the chromeos
  D-Bus clients, and Lumen never did. `lumen/ash_shell_init.cc` now creates
  `PowerManagerClient` (its fake, because Lumen has no powerd) and
  `PowerPolicyController` before `ash::Shell::CreateInstance()`, and destroys
  them after `ash::Shell::DeleteInstance()`, because `PowerStatus::Shutdown()`
  still removes its observer. The run that found this one had `kLiquidShell`
  off, so the fault was in the Lumen start-up, not in the port. Found with
  `gdb -batch -ex run -ex bt ./chrome --ozone-platform=x11`; the fix is checked
  against the headers only, no build was possible here.

- **The platform clients follow the system D-Bus when one answers.**
  `lumen/ash_shell_init.cc` now connects to the system bus before it creates
  `ash::Shell` and also puts the bus in `ShellInitParams::dbus_bus`, so Ash's
  own Hammerd and Usbguard clients are real too. When `Connect()` fails, it
  logs one warning and the clients run as fakes, which is the only state a
  machine without a system bus can start in. The bus is shut down after the
  shell and the power clients, because their destructors unregister objects and
  match rules from it. Checked in `dbus/bus.h`: `Connect()` is a blocking call
  that also returns true when the bus is already connected, and the real power
  client's `Init()` only needs a connected bus. No build was possible here.

- **The binary carries its ICU data and paks, and the shell creates the
  ResourceBundle before Ash starts.** `base::i18n::InitializeICU()` failed with
  "Invalid file descriptor to ICU data received" because `LazyInitIcuDataFile()`
  reads `base::DIR_ASSETS` + `icudtl.dat` and nothing had set that key. `main.cc`
  now points `DIR_ASSETS` at the directory of its own binary (from
  `base::FILE_EXE`), stops with a clear error when `InitializeICU()` still
  fails, registers `ui::RegisterPathProvider()` so `ui::DIR_LOCALES` resolves to
  `<binary dir>/locales`, and creates the process-wide `ResourceBundle` there.
  `lumen/BUILD.gn` builds two `repack()` targets into `$root_out_dir`:
  `chrome_100_percent.pak` (ash, ui, views and ui/chromeos image paks) and
  `locales/en-US.pak` (ui, ash, chromeos and ui/chromeos string paks), and puts
  both plus `//third_party/icu:icudata` in the executable's `data_deps`. A
  missing locale pak does not stop the process: the locale path is used only
  when the file exists, because `ResourceBundle::LoadLocaleResources()`
  `NOTREACHED()`s on a pak that exists but cannot be loaded; otherwise the
  instance is created from an empty buffer and the common pak is added on its
  own. The pak paths match `LoadChromeResources()` (which loads
  `chrome_100_percent.pak` on Linux) and the repack source lists in
  `ui/resources/BUILD.gn`; the ICU label comes from Chromium's
  `chrome/BUILD.gn`, because `third_party/icu` is not in this checkout. No
  build was possible here.

- **The real power client needs powerd, not just a system bus.** A plain
  desktop has a system bus, so the previous `Connect()` check let the real
  `PowerManagerClient` start where no powerd answers, and Ash then never got a
  battery state. `ash_shell_init.cc` now asks the bus daemon for the owner of
  `power_manager::kPowerManagerServiceName` with
  `Bus::GetServiceOwnerAndBlock(..., SUPPRESS_ERRORS)` and starts the real
  client only when the name has an owner; otherwise it starts the fake one. The
  same answer decides `ShellInitParams::dbus_bus`, so Ash's own Hammerd and
  Usbguard clients also stay fake on a bus without powerd, because such a bus
  is not a ChromeOS platform bus. One extra blocking name-owner query runs
  before the shell. Checked in `dbus/bus.h` (the query returns an empty string
  when no process owns the name) and `chromeos/dbus/power/power_manager_client.cc`
  (the service name comes from the header the client already includes). No
  build was possible here.

- **The audio pair and the session manager client start with the power
  clients, each gated on its own service.** `CrasAudioHandler` is what Ash
  reads the volume, the mute state and the device list through, and it needs
  `CrasAudioClient` first; `SessionManagerClient` is the lock-screen and
  shutdown client next to the power ones. `ash_shell_init.cc` now creates both
  in the same place as the power clients, and asks the bus daemon who owns
  `cras::kCrasServiceName` and `login_manager::kSessionManagerServiceName`
  before it starts the real client, so a plain desktop gets the fakes. The
  handler uses `AudioDevicesPrefHandlerImpl` on Lumen's local state, so the
  volume and mute values follow the same pref service as the rest of the shell.
  `ash::RegisterLocalStatePrefs()` does not register the audio device prefs (I
  checked Chromium's version of it), so `CreateLocalState()` now calls
  `ash::AudioDevicesPrefHandlerImpl::RegisterPrefs()` on the same registry; `mojo::NullRemote()` stands in for the media session controller,
  because Lumen has no media session service. A test stub is not used anywhere
  in the shell start-up. Shutdown runs
  in reverse: handler, audio client, session manager, then the power clients.
  The service names come from the `dbus-constants.h` headers that the clients'
  own `.cc` files include; `//chromeos/ash/components/audio`,
  `//chromeos/ash/components/dbus/audio`,
  `//chromeos/ash/components/dbus/session_manager` and
  `//mojo/public/cpp/bindings` are new deps of `ash_shell_init`. No build was
  possible here.
- **The network stack comes up with the shill clients, gated on shill's own
  name.** `NetworkHandler::Get()` checks before the network views can read
  anything, so `ash::NetworkHandler` must exist before `Shell::CreateInstance()`.
  It is built on the shill clients, so `ash_shell_init.cc` now calls
  `ash::shill_clients::Initialize(bus)` and `ash::NetworkHandler::Initialize()`
  only when `shill::kFlimflamServiceName` has an owner on the system bus; a
  plain desktop gets `ash::shill_clients::InitializeFakes()` and
  `ash::NetworkHandler::InitializeFake()`, whose fake state handler gives the
  views empty network lists instead of a crash. `InitializePrefServices()` is
  not called yet: it waits for a real profile `PrefService`, and Chrome calls
  it after the profile loads too. `NetworkHandler::Shutdown()` runs before
  `ash::shill_clients::Shutdown()`, because the handler observes the clients.
  New deps: `//chromeos/ash/components/dbus/shill`,
  `//chromeos/ash/components/network`; the service name comes from
  `third_party/cros_system_api/dbus/shill/dbus-constants.h`. No build was
  possible here.
- **The system bus is created from a moved `Options`.** `dbus::Bus` takes its
  `Options` by value, and `Options` has a deleted copy constructor (it is
  move-only), so `base::MakeRefCounted<dbus::Bus>(options)` fails to compile.
  `ConnectSystemBus()` now passes `std::move(options)`. I swept the tree for the
  same shape: every other `MakeRefCounted<dbus::Bus>` call site, including
  `lumen/kibaos_assistant_client.cc`, already moves its options, so this was the
  only one. The real build is the check.
- **`resources.pak` is built and loaded.** The session start-up stopped with
  `no resources.pak`, and neither `lumen_common_pak` nor `lumen_locale_pak`
  produced it. Chrome loads three packs, not two: the locale pack,
  `chrome_100_percent.pak` for the scaled images, and `resources.pak` for the
  unscaled ones, added with `ui::kScaleFactorNone`. `lumen/BUILD.gn` now has
  `lumen_resources_pak`, a repack of Ash's unscaled packs
  (`ash_public_unscaled_resources`, `quick_insert_resources`, `mahi_resources`,
  `vc_resources`, `coral_resources`) into `$root_out_dir/resources.pak`, listed
  in the executable's `data_deps`. `InitResourceBundle()` in `lumen/main.cc`
  adds that file to the bundle after the common pack, and logs a warning when
  it is missing so a build without it still starts. No build was possible here.
- **The ICU failure now names the file it tried.** The same
  `Invalid file descriptor to ICU data received` came back after `DIR_ASSETS`
  was pointed at the binary directory, and that message does not say where ICU
  looked. `main.cc` now prints the full `icudtl.dat` path and whether the file
  is there, because the two causes need different fixes: a build that does not
  copy the data (`//third_party/icu:icudata` copies
  `third_party/icu/chromeos/icudtl.dat` to `$root_out_dir/icudtl.dat` when
  `icu_copy_icudata_to_root_build_dir` is true, which is its default), or a
  binary that starts from a directory other than the one the build wrote. No
  build was possible here.
- **The unscaled packs are named targets, not directories.** GN reported
  "Unresolved dependencies": `//ash/public/cpp/resources` and the other four
  labels resolved to a target named `resources`, which those `BUILD.gn` files
  do not declare. `grit()` declares a `source_set(target_name)`
  (`tools/grit/grit_rule.gni:415`), so the names are the grit target names:
  `ash_public_unscaled_resources`, `quick_insert_resources`,
  `mahi_resources`, `vc_resources`, `coral_resources`. `lumen_resources_pak`
  now lists those five labels. The pak paths were already right, because
  `grit()` writes the pak named in the `.grd` to the target's gen directory,
  as the existing `ash_resources` repack does. No build was possible here.

## 4. Open risks

- No build here: phases 2–8 are written against headers read in this tree, and
  the first real compile already found two API mismatches in the clock widget.
  More may follow.
- The goo filter is an offscreen pass; it must stop when the slider is calm, or
  it costs GPU time while idle.
- Phase 5 touches shelf layout, which also feeds bubble anchoring and the
  "keep the shelf visible" rule. It stays behind the flag with a zero-width
  status area first.
- The tray bubble opens where the old tray corner is, not under the bar button.
  Moving it means reworking the max-height maths for the tray bubble
  (`GetMaxTrayBubbleHeight()` in `ash/system/tray/tray_utils.cc` measures the free
  space *above* the anchor, which is zero for an anchor at the top of the
  screen). That is a change of its own; the path the shell asked for works
  without it.
- Tab order across the shell is untested. The bar joins the focus cycle while
  it shows, and it is appended after the shelf's own widgets, so the expected
  order is shelf navigation, desk button, hotseat, then the bar. One look with a
  keyboard is needed to confirm it, and to confirm that Tab leaves a window for
  the bar at all.
- Phase 7b hooks the open and close animation for every window that opted into
  a visibility animation, not only app windows. Bubbles, dialogs and the
  backdrop containers now take the 0.92 scale too. This needs one look on
  hardware; the fallback is a narrower list of window types.
- Phase 7c makes the frame header translucent (0.88 alpha). That reads as glass
  only when the compositor blurs what is behind the window
  (`aura::kibaos::ApplySurfaceStyle`). If any window type skips that call, its
  header will look washed out. Needs one look on hardware.
- Phase 7c also makes a user theme affect the frame colour, which the old
  dialog-colour override hid. That is the intent, but it is a visible change for
  themed users.
- RTL is handled only where the Liquid Shell lays out its own children. The
  quick settings media row keeps its 4 DIP left inset and its artwork on the
  physical left, because that layout lives in `components/` and `views::BoxLayout`
  does not mirror. The desktop launcher keeps the RTL behaviour it already had.
- The launcher glass assumes the backdrop blur. Its layer sets
  `SetBackgroundBlur()` only when system blur is on; with blur off the fill is
  the translucent surface colour over a sharp backdrop, which reads as tinted
  rather than frosted. The shelf and the bar have the same assumption. The
  fallback is to keep the opaque token when system blur is off.
- Organic corners are dropped for windows and kept for Ash-painted glass. A
  window layer takes one rounded radius only, so an organic window needs a mask
  layer the size of the window, rebuilt on every resize, for about a pixel of
  difference. Windows stay circular until the rest of the port builds. Phase 8a
  draws the hairline on the corners the header really paints (the top two, as a
  circular path) and leaves the bottom square, so the outline never cuts across
  square content.
- The hairline layer covers the whole window, so a resize repaints one
  full-window transparent layer per frame. If that shows in a profile, the same
  picture can be drawn with `ui::LayerNinePatch` the way
  `HighlightBorderOverlay` does it, so a resize stretches cached corners
  instead of repainting.
- The 0.23 s settle and the 0.92 scale are taste values. They come from the
  phase 1 tokens and one measured curve, not from a display.
- Phase 6 resizes a widget every frame during the island animation. That is one
  small `SetBounds()` per frame on a 360 DIP strip; if the profiler shows it,
  the island can animate a layer inside a fixed widget instead.
- The island is above the bar but below the hotseat, because the shelf stacks
  the hotseat last. They never overlap at the opposite edges of the screen, and
  each display stacks its own copies inside its own shelf container, so the
  order stays a note for a display that puts its shelf at the top edge.
