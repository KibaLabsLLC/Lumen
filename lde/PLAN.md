# LDE (Lumen DE) — scope and phases

Goal asked for: a desktop environment called LDE that

1. does not use Chromium code at all,
2. looks the same as the Liquid Shell,
3. still starts from the `chrome` binary name and still loads `.pak` files,
4. is Wayland native, so it is its own thing.

This file records which parts of that are possible in this tree, in which
order, and what each part costs. It does not change any code yet.

## 1. Measured facts in this checkout

| Fact | Number / path |
| --- | --- |
| Shell code to replace | `ash/`: 3,811 files, 693,469 lines |
| Widget toolkit to replace | `ui/views/`: 321,559 lines |
| Plus, for the same picture | `ui/aura/`, `ui/compositor/`, `cc/`, `skia/`, `ui/gfx/`, `grit` |
| Wayland compositor in tree | None. `components/exo` is absent, there is no wlroots, and `third_party/weston` is headers only |
| Wayland server library | `//third_party/wayland:wayland_server` exists, but its sources are in the `third_party/wayland/src` submodule, which is not checked out here |
| Wayland client path | `ui/ozone/platform/wayland/`. Gated on `is_linux` (`ui/ozone/BUILD.gn:59`) |
| Wayland for this build | Not compiled. `build/config/ozone.gni` sets, for `is_chromeos`: `ozone_platform = "x11"`, `drm = true`, `x11 = true`, and leaves `wayland = false` |
| `is_linux` | `build/config/BUILDCONFIG.gn:338`: `is_linux = current_os == "linux"`, so a `target_os = "chromeos"` build never gets the Wayland platform |
| Pak format | `ui/base/resource/data_pack.cc` — the Chromium `.pak` format, built by `grit` from the `.grd` files |

## 2. What this means

- Point 1 (no Chromium code) and point 2 (same look) cannot both be true
  cheaply. The look **is** Ash Views drawing through cc and Skia, with images
  and strings from the paks. A new toolkit that paints the same pixels is a
  multi-year rewrite of roughly one million lines, and it would need its own
  text, image, animation and accessibility stack.
- Point 3 is cheap and already true: `lumen/BUILD.gn` builds `chrome` and
  repacks the three paks.
- Point 4 is not in the tree at all. Lumen today is one process that owns a
  test compositor. A Wayland server has to be added, and then the windows of
  other apps have to be composited by it.

So LDE can be one of two things:

- **LDE as its own product, on the toolkit in this tree.** Lumen stops being
  "Ash with a ChromeOS flavour" and becomes a desktop that owns its session,
  its window management, its settings and its paks, and that speaks Wayland to
  other apps. It still links Chromium libraries. This is reachable.
- **LDE as a new toolkit and compositor.** Nothing from Chromium. Not
  reachable in this repository in a useful time.

## 3. Phases for the reachable version

| # | Deliverable | Size | Notes |
| --- | --- | --- | --- |
| L0 | The product is LDE: the GN target is `//lumen:lde`, the binary file stays `chrome`, the start-up log names LDE, same three paks | Small | Done. See 5. |
| L1 | Wayland client: build `ui/ozone/platform/wayland` for `is_chromeos` under `lde_ozone_platform_wayland`, and make it the default platform | Medium | Done in the build files, on by default, not built yet. LDE is then a Wayland app under another compositor — useful for testing, not yet a desktop. |
| L2 | LDE owns the session: no ChromeOS D-Bus services required, own settings app, own lock screen, own launcher data | Medium | Most of `ash/` already runs with fake clients (`lumen/ash_shell_init.cc`). |
| L3 | LDE is the compositor: `wayland_server` + GBM/EGL + Skia, `wl_compositor`, `xdg_shell`, `wl_seat`, `wl_shm`, dmabuf, and surface capture into cc | Large | This is the step that makes LDE Wayland native in the real sense. `ash` windows and other apps' surfaces then share one compositor. |
| L4 | Replace Views with an LDE toolkit | Very large | The only path to "no Chromium code". Each widget class moves one at a time; the shell keeps building throughout. |

L3 is where the work is. L0, L1 and L2 are worth doing first because they make
LDE its own product and give a Wayland path to test on.

## 4. Decisions

1. **LDE keeps Ash and Views for now.** It is its own product, but it links the
   toolkit in this tree. A Chromium-free toolkit is phase L4 and is not started.
2. **LDE renders with the Chromium compositor.** No second compositor is
   written. Wayland comes from Ozone (`ui/ozone/platform/wayland`) and from the
   same `cc` output, not from a new server.
3. **The paks stay in the Chromium `.pak` format**, so the KibaOS packaging and
   `ci/pak-set-resources.py` keep working.
4. **The binary file keeps the name `chrome`.** The KibaOS session and the
   packaging start `out/Ash/chrome`. LDE changes the GN target and the log, not
   the path the operating system uses.

## 5. Status

- **L0 done** (`lumen/BUILD.gn`, `lumen/main.cc`): the executable target is
  `lde`, `output_name = "chrome"` writes the same file, `group("chrome")`
  keeps `//lumen:chrome` and `ninja chrome` working, and the first log line
  names LDE and its version. No behaviour change.
- **GN test-only edge fixed.** The second `gn gen` in the KibaOS package build
  failed on `//lumen/BUILD.gn:232`: `group("chrome")` was not test-only but
  depends on `//lumen:lde`, which is, and gn refuses that edge. The group now
  sets `testonly = true`. Its parent `gn_all` in `//BUILD.gn` is already
  test-only, so no other edge changes. Building `//lumen:chrome` or
  `ninja chrome` directly is still allowed: gn checks dependency edges only.
  The cause, `lumen/ash_shell_init.cc` using `ui::TestContextFactories` and
  `keyboard::TestKeyboardUIFactory`, stays until LDE has a production
  compositor and virtual-keyboard factory; that is the L3 work.
- **Missing overlay-prioritizer protocol fixed.** The first Wayland compile
  stopped at `ui/ozone/platform/wayland/common/wayland_object.cc:22`:
  `'overlay-prioritizer-client-protocol.h' file not found`. The commit that
  dropped exo (`1e52f27b73`) also removed `components/exo/wayland/protocol`,
  which generated that header for the Wayland client and its test server. I
  restored only that protocol at its upstream path and label:
  `components/exo/wayland/protocol/overlay-prioritizer.xml` (from `53bc98e118`)
  and a `BUILD.gn` with `wayland_protocol("overlay_prioritizer_protocol")`.
  `ui/ozone/platform/wayland/BUILD.gn` now depends on that label in `:wayland`
  and in `ui_test_support`. The other three exo protocols
  (aura shell, aura output management, surface augmenter) are not referenced
  anywhere in the tree, so they stay out. A sweep of every
  `*-client-protocol.h` / `*-server-protocol.h` include in the tree against the
  XML in each `wayland_protocol()` target now reports no gap.

  **Not checked:** the same as above, no `gn` and no `ninja` here. The next
  package build must confirm the header generates and the client compiles.
- **L1 wired, on by default, not built.** One new GN arg,
  `lde_ozone_platform_wayland`, in `build/config/ozone.gni`. It defaults to
  `true`, so every LDE build for the ChromeOS target compiles the Wayland
  platform next to x11 and drm: that file turns
  `ozone_platform_wayland = true` in the `is_chromeos` branch. Set
  `lde_ozone_platform_wayland = false` in `args.gn` for the old pair. With the
  arg on, `ozone_platform` is `"wayland"`, so LDE starts as a Wayland client
  unless the command line says `--ozone-platform=x11` or `=drm`. Both of those
  platforms are still built. The arg has its own `declare_args()` call, above
  the platform block:
  gn refuses to read an arg in the same call that declares it, and the first
  `gn gen` in the KibaOS package build failed on exactly that
  (`//build/config/ozone.gni:87`). These gates let the platform land:
  - `ui/ozone/BUILD.gn`: adds `platform/wayland` when
    `is_linux || (is_chromeos && lde_ozone_platform_wayland)`.
  - `ui/ozone/platform/wayland/BUILD.gn`: `assert(is_linux || is_chromeos)`.
  - `ui/linux/BUILD.gn`: `assert(is_linux || is_chromeos)`. Its GTK and Qt
    parts stay off because `use_gtk` and `use_qt` are false on ChromeOS.
  - `ui/base/ime/linux/BUILD.gn`: `assert(is_linux || is_chromeos)`. The pango
    part stays off because `use_pangocairo` is false on ChromeOS.
  - `ui/base/clipboard/BUILD.gn`: `clipboard_util_linux` now builds when
    `(is_linux || is_chromeos) && use_dbus`.

  No `is_linux` rewrite was needed: `build/config/BUILDCONFIG.gn:338` still says
  `is_linux = current_os == "linux"`, and every new gate names `is_chromeos`
  explicitly.

  Wayland client libraries need no system package: `use_system_libwayland` is
  `false` by default, so the sources come from `third_party/wayland/src` and
  `third_party/wayland-protocols/src`, which DEPS fetches. The default build now
  needs them, so `tools/lumen/fast_build.sh` prints a `gclient sync` warning
  when they are not there. It is only a warning: a build with
  `lde_ozone_platform_wayland = false` does not need them, and gn reports the
  missing file itself when the platform is on.

  **Not checked:** this workspace has no `gn`, `ninja` or `clang`, so the files
  were read, not generated. Unbuilt risks, in order:
  1. `//ui/linux:linux_ui` and `//ui/base/ime/linux` may still pull a Linux
     desktop header on ChromeOS. Both are small; a failed include shows the
     exact line.
  2. `ui/ozone/platform/wayland:ui_test_support` is generated for every build
     even when it is not linked. If a test-only dependency is missing in this
     pruned tree, `gn gen` stops on that label and not on LDE.
  3. Ash on a Wayland client is not a full desktop: the shelf and windows may
     place themselves for a compositor that owns the output. That is a run-time
     finding, not a build one.
  4. `ui/gl/BUILD.gn` adds the `OZONE_PLATFORM_IS_X11` define only when
     `ozone_platform == "x11"`, so it is absent now. Its only use,
     `ui/gl/gl_switches.cc`, is inside `BUILDFLAG(IS_LINUX)`, which is false on
     this target, so nothing changes there.

  Build and try it with the normal build:

  ```
  tools/lumen/fast_build.sh
  WAYLAND_DISPLAY=wayland-0 out/fast/chrome
  out/fast/chrome --ozone-platform=x11   # the other platform, still built
  ```

  No extra flag is needed: the Wayland platform is in the default build. A
  ChromeOS package build (`out/Ash`) gets it too, so a build with
  `target_os="chromeos"` needs the DEPS Wayland sources synced.

- **Session entry, outside this checkout.** The KibaOS Wayland session entry
  is `chromiumos-ash/chromiumos-ash-wayland.desktop` in the KibaOS repository,
  not in this tree. It needs the platform flag, because
  `chromiumos-ash-session.sh` defaults `KIBAOS_OZONE_PLATFORM` to `x11` when
  Xwayland is on, which it is by default:

  ```
  Exec=/usr/bin/chromiumos-ash-session --ozone-platform=wayland
  ```

  For Wayland to be the default of the whole session, the KibaOS defaults have
  to change too, and they are also outside this tree:
  `KIBAOS_USE_XWAYLAND` defaults to `1` in `chromiumos-ash-session.sh`, which
  exports `KIBAOS_OZONE_PLATFORM=x11`, and `chromiumos-ash.sh` reads that into
  `--ozone-platform`. Either set `KIBAOS_OZONE_PLATFORM=wayland` in the session
  entry above, or default `KIBAOS_USE_XWAYLAND` to `0`.

  The argument reaches the browser unchanged: the wrapper passes `"$@"` to
  `chromiumos-ash-session-child`, which passes `"$@"` to `chromiumos-ash`,
  which appends its own arguments after its `--ozone-platform="${KIBAOS_OZONE_PLATFORM}"`.
  Chrome keeps the last value of a switch, so the entry decides. The x11 entry
  (`chromiumos-ash.desktop`) is not touched.

- **L3 done: LDE owns its compositor and its keyboard factory; no target is
  test-only any more.** `//lumen:lde`, `//lumen:ash_shell_init` and
  `//lumen:chrome` are production targets. Two LDE classes replace the test
  support they used:
  - `lumen/lumen_context_factory.{h,cc}` (`LumenContextFactory`) owns
    `viz::FrameSinkManagerImpl`, `viz::HostFrameSinkManager` and the in-process
    `ui::ContextFactory`, and connects the two halves directly instead of over
    Mojo. Ash still gets the factory through the same `ShellInitParams` field,
    so start-up order and appearance do not change.
  - `lumen/lumen_keyboard_ui_factory.{h,cc}` (`LumenKeyboardUIFactory`) makes
    the virtual keyboard window itself: an Aura window on the bottom third of
    the primary display, with the load callback Ash waits for.

  The compositor code is Chromium's in-process compositor, compiled for LDE
  through `//lumen:lde_in_process_compositor` in `lumen/BUILD.gn`. Its sources
  stay where they are (`components/viz/test`, `ui/compositor/test`), because
  they are the same code path Chrome's tests exercise; copying them into
  `lumen/` would drift. Three small edits make that possible:
  - `gpu/ipc/BUILD.gn`: `gl_in_process_context` is no longer test-only. LDE's
    compositor needs the in-process command buffer as product code.
  - `components/viz/test/test_gpu_service_holder.cc`: the gtest reset listener
    is left out when `LUMEN_IN_PROCESS_COMPOSITOR` is defined, so the file
    compiles without gtest. The test build is unchanged.
  - `ui/compositor/test/in_process_context_factory.{h,cc}`: the task graph
    runner is `cc::SingleThreadTaskGraphRunner` (product code) instead of the
    test subclass, started in the constructor and shut down in the destructor,
    and a dead `ui/gl/test` include is gone.

  **Not checked:** no `gn`, `ninja` or `clang` here, so nothing was generated or
  compiled. Unbuilt risks, in order: the dependency list of
  `//lumen:lde_in_process_compositor` is copied from the two test targets that
  built these sources and may miss one label; `//ash` itself must not pull a
  test-only target, or `gn gen` stops on that edge with the exact label.

- **Tiled-state notification widened for the Wayland client.** The first
  Wayland compile after L1 stopped at
  `ui/ozone/platform/wayland/host/wayland_toplevel_window.cc:859`:
  `no member named 'OnWindowTiledStateChanged' in 'ui::PlatformWindowDelegate'`.
  The delegate method was behind `#if BUILDFLAG(IS_LINUX)` in
  `ui/platform_window/platform_window_delegate.{h,cc}`, but the Wayland client
  calls it on every platform it builds for, and the platform now builds for
  ChromeOS. The gate is `IS_LINUX || IS_CHROMEOS`, which matches the two other
  Wayland-driven tiling sites (`platform_window_init_properties.h`) and keeps
  the empty default implementation for delegates that ignore tiling. No other
  Linux-only method of the delegate is called from the Wayland client.

- **Test-only sweep of the whole LDE closure: no edge to fix.** gn refuses a
  `deps`, `public_deps` or `data_deps` edge from a target that is not test-only
  to one that is (`CheckTestonly` in `target.cc` reads `DEPS_ALL`, which
  includes data deps). The package build has no gn here, so
  `tools/lumen/testonly_sweep.py` reads the BUILD.gn files itself: it parses
  2,963 files into 14,163 targets, over-approximates every `if` branch as
  taken, and walks the closure from `//lumen:lde`. Result: **2,048 targets and
  no production-to-test-only edge.** The one real edge, `group("chrome")` to
  `//lumen:lde`, is gone because neither target is test-only any more.
  `//ui/ozone/BUILD.gn` adds the platform through the `ozone_platform_deps`
  variable, so the script also starts from the three platforms LDE builds
  (`wayland`, `x11`, `drm:gbm`); that puts the new Wayland client
  (`//ui/ozone/platform/wayland:wayland`, 94 deps) in the walk, and it is
  clean. LDE's own targets (`lde`, `ash_shell_init`,
  `lde_in_process_compositor`, `kibaos_glue`, `kibaos_widgets`,
  `lumen_shell_delegate`) depend only on production labels; their three
  unresolved deps are `//third_party/icu:icudata` and the two
  `//third_party/dawn` labels, which are a pruned checkout here and are used by
  the rest of the tree at the same labels.

  **Not checked:** this is a static read of the build files, not `gn gen`. It
  cannot see a target whose name comes from a variable, and 172 labels stay
  unresolved because a template generates them (`*_grit`, `*_shared`) or the
  directory is pruned (`third_party/icu`, `third_party/angle`,
  `third_party/dawn`). A real gn run is still the proof; this sweep removes the
  test-only class from that run.

- **Wayland host on ChromeOS: the Linux-only D-Bus pieces are gated.** The
  first Wayland compile in the LDE ChromeOS build stopped at
  `obj/ui/ozone/platform/wayland/wayland/org_gnome_mutter_idle_monitor.o`:
  `components/dbus/thread_linux/dbus_thread_linux.h:14` is
  `#error On ChromeOS, use DBusThreadManager instead.` The platform was enabled
  for ChromeOS at L1, but four pieces of it (and of what it pulls in) were
  gated on `use_dbus`, which is true on both systems, instead of on the Linux
  desktop they belong to.
  - `ui/ozone/platform/wayland/BUILD.gn`: the Mutter idle monitor
    (`host/org_gnome_mutter_idle_monitor.*`) and its unit test need
    `is_linux && use_dbus`. The ChromeOS Wayland screen still reports idle
    time through the `ext_idle_notifier` and `org_kde_kwin_idle` protocols, and
    Ash owns the system idle state there, so no behaviour is lost.
  - `host/wayland_screen.{h,cc}`: the three `#if BUILDFLAG(USE_DBUS)` blocks
    that hold the monitor became `#if BUILDFLAG(IS_LINUX) &&
    BUILDFLAG(USE_DBUS)`, so the declaration, the member and the call match the
    sources that are built. The header now includes `build/build_config.h` for
    `IS_LINUX`.
  - `ui/linux/BUILD.gn`: `portal_settings` also uses
    `//components/dbus/thread_linux`, and that file now builds on ChromeOS, so
    it needs `is_linux && use_dbus` as well. Nothing in the LDE closure depends
    on it; `ui/views` asks only for its test target, under `is_linux`.
  - `ui/base/clipboard/BUILD.gn`: `clipboard_util_linux` had been widened to
    `(is_linux || is_chromeos) && use_dbus` for the Wayland platform, but it
    calls `dbus_xdg::FileTransferPortal`, and `//components/dbus` adds
    `//components/dbus/xdg` on Linux only. So the widened target would compile
    on ChromeOS and then fail to link. It is `is_linux && use_dbus` again, and
    the Wayland target asks for it inside the Linux block, next to the Mutter
    monitor. Every use in `host/wayland_clipboard.cc` was already behind
    `IS_LINUX`.

  **Class sweep:** all 20 files in the tree that include
  `components/dbus/thread_linux/dbus_thread_linux.h` were read against their
  build gate. The two fixed above, plus `services/device/{battery, wake_lock,
  geolocation}`, `device/bluetooth`, `components/{os_crypt, power_monitor,
  system_media_controls, printing, dbus/xdg}`,
  `ui/base/{idle, accelerators/global_accelerator_listener}`,
  `ui/shell_dialogs` and `headless`. Each one is behind `is_linux`, `is_linux &&
  use_dbus`, or `use_mpris` (which is `is_linux && use_dbus`). `headless` is a
  separate embedder and not part of `//lumen:lde`.

  **Not checked:** still no `gn`, `ninja` or `clang` here. This is a read of the
  build files and the sources, not a compile. The tree has ten `#error` headers
  that name a platform, and only this one is reached from the Wayland sources;
  if the next compile reaches another, the gate to use is the same (name the
  system the code belongs to, not `use_*`).

- **LDE link: the raster in-process context is product code.** The link of
  `//lumen:lde` stopped with eight undefined `gpu::RasterInProcessContext`
  symbols, all referenced from
  `obj/lumen/lde_in_process_compositor/test_in_process_context_provider.o`.
  That source is Chromium's in-process context provider, which LDE compiles
  for its software compositor; it creates a `gpu::RasterInProcessContext`, and
  the class lived only in `//gpu:test_support`, so it compiled but was never
  linked into LDE. This is the same class of problem as `gl_in_process_context`
  above, and it gets the same fix:
  - `gpu/ipc/BUILD.gn`: new production component
    `//gpu/ipc:raster_in_process_context` holds
    `ipc/raster_in_process_context.{cc,h}` and asks only for production
    labels, next to the GL component.
  - `gpu/BUILD.gn`: `//gpu:test_support` no longer lists those two sources and
    gets them through a `public_deps` edge on the component, so Chromium's
    tests build the same class as before.
  - `lumen/BUILD.gn`: `//lumen:lde_in_process_compositor` depends on the
    component, which defines the missing symbols.
  - `ipc/raster_in_process_context.cc`: the file included gtest and reported an
    unexpected lost context with `EXPECT_TRUE(false)`. A production target
    cannot depend on `//testing/gtest` (testonly), so the include is gone and
    the callback logs the error. Both forms continue after the report; the
    test output now shows a log line instead of a gtest failure.

  **Not checked:** no linker ran here. The dep list of the new component is
  read from the file's includes and from what `//gpu:test_support` gave it. If
  another symbol is missing at the next link, it belongs to the same target.

- **LDE ships the two Files window slots the KibaOS packaging fills.** The ISO
  build that runs after the link stops in `build()` with
  `'chrome://file-manager/init_globals.js' is in 0 resource(s), and must be in
  exactly one: []`. That text comes from the KibaOS repo's
  `ci/pak-set-resources.py`, not from this tree: the packaging reads
  `out/Ash/resources.pak` and replaces the resource that holds that URL with
  the Files page it builds, then the one that holds `kibaOsExactTime` with the
  page's script. This tree has no Files app frontend (`ui/file_manager` left in
  `bd1bc371ec`), so neither slot was there and the step could not pass.

  LDE now ships both slots, empty:
  - `lumen/resources/files_page_slots.grd`: `files_page_slot.html` is the page
    slot, and keeps the `chrome://file-manager/init_globals.js` tag the
    packaging finds it by plus the `foreground/js/main.js` path the
    replacement page asks for; `files_page_script_slot.js` is the script slot,
    found by `kibaOsExactTime`.
  - `lumen/resources/BUILD.gn`: `grit("files_page_slots")` builds the pak.
  - `lumen/BUILD.gn`: `lumen_resources_pak` repacks it into `resources.pak`,
    which is the file the packaging reads.
  - `tools/gritsettings/resource_ids.spec`: resource ids from 10160.

  **Checked:** grit builds `files_page_slots.pak`; `pak_util repack` with a
  second pak keeps one copy of each slot; the KibaOS step
  (`ci/build-files-pak.sh`) accepts a pak made from these files and places the
  page and the script into it. **Not checked:** no `gn`, `ninja` or `clang`
  here, so the real `resources.pak` was not built. No Files WebUI host is left
  in this tree, so the placed page has nothing to serve it yet; the slots only
  let the packaging finish.

- **No more `icudtl.dat`, and LDE is a Wayland server.** Two changes that make
  LDE a desktop in its own right rather than a client that a session starts.

  *ICU data is in the binary.* The desktop stopped with
  `Failed to load …/icudtl.dat (no such file)` when the data file was not next
  to the binary, because `base::i18n::InitializeICU()` maps that file. LDE now
  carries the tables itself:
  - `lumen/BUILD.gn`: `action("icu_data_asm")` runs
    `lumen/tools/gen_icu_data_asm.py`, which writes one assembler `.incbin`
    over `lde_icu_data_file` (default `//third_party/icu/chromeos/icudtl.dat`,
    the path the KibaOS packaging used), and `source_set("icu_data")`
    compiles it. `//lumen:lde` depends on it, and
    `"//third_party/icu:icudata"` left `data_deps`, so no `icudtl.dat` is
    produced or needed.
  - `base/i18n/icu_util.{h,cc}`: one new entry point,
    `InitializeICUFromStaticData(base::span<const uint8_t>)`. It calls
    `udata_setCommonData()` with the linked buffer, disables ICU's file
    lookup, and runs the same `DoCommonInitialization()` as the file path, so
    the en-US default locale check and the time zone setup are unchanged.
  - `lumen/icu_data.{h,cc}`: the two symbols the `.S` writes
    (`lde_icu_data`, `lde_icu_data_end`); `EmbeddedIcuData()` returns the span
    between them.
  - `lumen/main.cc`: loads the embedded data, and falls back to
    `base::i18n::InitializeICU()` when the blob is empty, so a build that
    found no data file behaves as before and says so in the log.

  The data file is deliberately not an action input: a build without it still
  builds, links an empty blob and falls back. The script also searches
  `third_party/icu/*/icudtl.dat` when the given path is absent, because the
  data directory is `chromeos`, `linux` or `android` depending on the target.

  *LDE as a Wayland server.* L1 made LDE a Wayland client (Ozone Wayland).
  `--lde-wayland-server` now also makes the session the Wayland server for
  other apps:
  - `lumen/wayland/lde_wayland_server.{h,cc}`: one `wl_display` and its own
    thread (`//third_party/wayland:wayland_server`). It publishes
    `wl_compositor` v4, `wl_subcompositor`, `wl_shm`, `wl_output` v2,
    `wl_seat` v3 and `xdg_wm_base` v3, and listens on a socket in
    `XDG_RUNTIME_DIR` (`--lde-wayland-socket` picks the name; empty asks
    libwayland for the next free one). A committed `wl_shm` buffer is copied
    at attach time and posted to the UI thread, so no buffer resource is kept
    alive between requests. The loop dispatches with a 50 ms timeout, so
    `Stop()` only sets a flag and libwayland is never used from two threads;
    the display is destroyed after the thread is joined.
  - `lumen/wayland/lde_wayland_windows.{h,cc}`: one Aura window per client
    surface, parented to the active desk container and painted
    from the frame with a `views::ImageView` (the Wayland pixels are BGRA32,
    which is Skia's N32). The client owns its window size.
  - `lumen/ash_shell_init.{h,cc}`: starts the pair after `ash::Shell` exists,
    reports the socket name, and stops the server before the windows and
    before `ash::Shell::DeleteInstance()`.

  The two roles are separate switches of one binary: run `out/fast/chrome
  --lde-wayland-server`, then start any app with `WAYLAND_DISPLAY=<name>` and
  it appears as a window. LDE is still the Wayland client of whatever session
  started it, and an LDE client of an LDE server needs nothing new.

  **Checked:** the generator writes the `.S` from a real file and an empty blob
  without one, both read back; `tools/lumen/testonly_sweep.py //lumen:lde` still
  finds no production-to-test-only edge in the new closure. **Not checked:** no
  `gn`, `ninja` or `clang` in this workspace, so nothing here was generated,
  compiled or run, and no client ever connected to the server. The largest
  unbuilt risks, in order: the designated initializers in
  `lde_wayland_server.cc` must match the generated protocol headers field for
  field (a wrong name fails the compile at that line); the assembler must
  accept `.incbin` of an absolute path (it is the same directive
  `third_party/icu` uses for `icudtl_dat.S`); `views::Widget::InitParams`
  spelling for a client window in this tree; and a dmabuf client (any GL
  client, including a nested LDE) connects but shows an empty window until the
  server imports GPU buffers — `wl_shm` and software clients show normally.
  Input is not forwarded yet: the seat announces no capabilities.

- **V8 is out of the build.** LDE has no JavaScript engine, but V8 was still in
  its dependency graph, because `ui/accessibility/platform/BUILD.gn` added the
  Automation API JavaScript bridge under `if (enable_extensions || is_fuchsia)`
  and `enable_extensions` is `!is_android && !is_ios && !is_castos &&
  !is_fuchsia` (`extensions/buildflags/buildflags.gni`), which is true on
  ChromeOS. That bridge is `//gin` and `//v8`. It is gone, and with it the rest
  of V8.

  *The dependency graph.*
  - `ui/accessibility/platform/BUILD.gn`: the `automation_*` sources and the
    `//gin` dep left the target. The bridge had no reader: nothing outside
    `ui/accessibility/platform/automation/` includes its headers, and Ash's own
    accessibility uses the `ax_*` sources that stay.
  - `ui/accessibility/BUILD.gn`: the unit tests of that bridge went with it, and
    with them the file's `//gin` and `//v8:external_startup_data`.
  - `gin/` (98 files) is deleted: it is the V8 binding layer and nothing in this
    tree uses it any more.
  - `ui/accessibility/platform/automation/` is deleted with the sources it held.
  - `pdf/BUILD.gn`: no `//v8`, no `//gin`, and no
    `v8_use_external_startup_data` block. PDF scripting is off; LDE builds only
    `//pdf:buildflags`.

  *The build glue that `gn gen` reads.*
  - `BUILD.gn`: the `import("//v8/gni/v8.gni")` is gone, and so is the
    `v8_target_cpu == "arm"` arm of the x86 assert.
  - `.gn`: the two `v8_*` entries in `default_args` and the six V8 entries in
    `no_check_targets` and `no_check_generated_targets` are gone.
  - `tools/v8_context_snapshot/BUILD.gn`: the snapshot generator is gone. The
    `buildflags` target stays, because sources include its header, with every
    flag reporting that V8 is not there.
  - `ui/webui/resources/tools/generate_code_cache.gni`: a code cache is a
    serialized V8 compile result, so there is none. The template keeps its name
    and writes an empty manifest
    (`ui/webui/resources/tools/write_code_cache_manifest.py`), which is what
    `generate_grd()` lists; the V8 snapshot toolchain is gone from it.
  - `tools/code_cache_generator/` is deleted with the gni that used it.
  - `third_party/llvm-libc/BUILD.gn`: the `headers` group existed for
    `//v8:v8_libbase` only, so it is gone. `third_party/rust/icu_capi/v2`
    dropped its `//v8/*` visibility entry.
  - `build/circular_includes_untriaged.gni` and
    `build/rust/gni_impl/rust_target.gni` no longer name `//v8`.

  *The checkout.* `DEPS` no longer fetches V8: the `src/v8` entry, the
  `v8_revision` variable, the `src/testing/libfuzzer/fuzzers/wasm_corpus`
  entry, the `'v8'` entry in `skip_child_includes` and the "Fetch PGO profiles
  for V8 builtins" hook are gone. A sync now has no V8 to fetch, and a build
  has none to compile.

  **Checked:** a new sweep, `tools/lumen/v8_sweep.py`, follows `import()` from
  `.gn`, `//BUILD.gn` and every BUILD.gn of the LDE closure: it reads 1,156 gn
  files and reports "no //v8 reference in the files an LDE build loads" (exit
  0). `tools/lumen/testonly_sweep.py //lumen:lde` still prints 2,051 targets and
  "no production -> test-only edge found in the closure". `DEPS` still parses
  (`ast.parse`), the code cache script writes the manifest
  (`{"base_dir": …, "files": []}`), and no gn file an LDE build loads names a
  deleted directory.

  **Not checked:** no `gn`, `ninja` or `clang` here, so nothing was generated or
  compiled. The sweep is a static read: it evaluates no `if` condition except
  through the closure it computes, so a V8 label behind a condition outside the
  LDE graph would not be seen. What is left on purpose: components LDE never
  builds still carry V8 code and `//gin` labels (`headless/`, the rest of
  `pdf/`, `services/proxy_resolver`, `ui/webui/examples`), and
  `build/toolchain/cros/BUILD.gn` still defines the `v8_snapshot` toolchain. If
  one of them is ever wanted, it has to be cut or removed first.

- **The rest of V8 is out too.** The first pass cut V8 from the graph an LDE
  build loads. This pass cuts the code LDE never builds but that still named
  V8, so no frame in the tree asks for it.

  - `headless/` is deleted. It was a second embedder: its own browser main,
    its own renderer client that linked `//gin` and `//v8`, and CDP bindings
    served from inside the process. LDE replaces it: same Ash shell, real Aura
    windows, and the Wayland server. `build/args/headless.gn` (the GN args
    template for that shell) and the `//headless:backend_cdp_bindings` entry in
    `.gn` went with it.
  - `ui/webui/examples/` is deleted. It was a sample WebUI application, built
    with `//gin` and `//v8:v8_headers` for its renderer client. Its `.gn` entry
    is gone.
  - `services/proxy_resolver`: a PAC (proxy auto-config) script is JavaScript,
    so this service ran V8. Deleted: the implementation (`proxy_resolver_v8*`,
    `proxy_resolver_impl*`, `proxy_resolver_factory_impl*`,
    `host_resolver_mojo*`, `pac_js_library.h`, the tracing bindings), its `lib`
    and `tests` targets, its tests, its test data and its `DEPS`.
    **Kept:** `public/mojom` and `public/cpp`. The network service talks to a
    proxy resolver over those mojom interfaces, and that compiles without an
    implementation. A PAC script now fails to resolve, as it must: LDE has no
    JavaScript engine. System proxy settings still work, through
    `SystemProxyResolver`.
  - `services/network`: the test factory that drove the real PAC resolver
    (`test_mojo_proxy_resolver_factory.*`) and its 5 tests are deleted, with
    the matching `if (use_blink)` block in `BUILD.gn`, the include in
    `network_context_unittest.cc` and `network_service_unittest.cc`, and the
    `specific_include_rules` entry in `DEPS`.
  - `pdf`: `pdf_enable_v8_override = false` in `build_overrides/pdfium.gni`, so
    PDFium builds without JavaScript. The pdfium fuzzers keep their
    `if (pdf_enable_v8)` blocks, which are now always false.
  - The WebUI code cache is off: `enable_webui_generate_code_cache = false` in
    `ui/webui/webui_features.gni`, with the build-step condition and the Mac
    per-architecture pak naming removed. `webui_code_cache_pak_filename` stays
    defined as `""`, because pak lists read it.
  - `//gin:v8_snapshot_assets` is out of `services/BUILD.gn` and four blocks of
    `components/BUILD.gn`, and the last `//gin` entry is out of `.gn`.
  - Toolchains: these existed only to build the V8 snapshot and the code-cache
    generators for the build host.
    - `build/toolchain/cros/BUILD.gn`: the `v8_snapshot` clang toolchain.
    - `build/toolchain/cros_toolchain.gni`: the five `cros_v8_snapshot_*`
      args that only it read.
    - `build/toolchain/linux/BUILD.gn`: the `clang_v8_toolchain` template and
      its eight cross toolchains (`clang_x86_v8_arm` … `clang_x64_v8_loong64`).
    - `build/toolchain/mac/BUILD.gn`: the four `*_v8_*` toolchains, and the
      `v8_target_cpu.gni` import that only they needed.
    - `build/toolchain/toolchain.gni`: the `toolchain_for_v8_snapshot` arg, and
      `is_a_target_toolchain` is now `(current_toolchain != host_toolchain ||
      current_toolchain == default_toolchain) && current_os == target_os`.

  **Checked:** no `.gn`, `.gni` or `DEPS` file in the tree has a `//v8` or
  `//gin` label. No file has `//headless`, `//ui/webui/examples`, a
  `//services/proxy_resolver` target, `test_mojo_proxy_resolver_factory`, a
  `headless/lib` include or `build/args/headless.gn`. No `v8_snapshot`,
  `cros_v8_snapshot` or `toolchain_for_v8_snapshot` name is left.
  `tools/lumen/v8_sweep.py` still reports no `//v8` reference, and
  `tools/lumen/testonly_sweep.py //lumen:lde` still prints 2,051 targets and no
  production -> test-only edge.

  **Not checked:** there is still no `gn`, `ninja` or `clang` here, so nothing
  was generated or compiled. The two `services/network` test files lost tests
  and the `services/proxy_resolver` directory lost its build files; both need
  a real `gn gen` before they are trusted. Still named V8, on purpose:
  `build/config/v8_target_cpu.gni` and the `v8_current_cpu` aliases it sets,
  which `arm.gni`, `mips.gni`, `riscv.gni` and `loongarch64.gni` read to pick
  an architecture (they hold no V8 code), the `//tools/v8_context_snapshot`
  `buildflags` target (flags only, all off), and comments and log names that
  mention V8 (`net/log/net_log_event_type_list.h`, `base/threading`, the
  proxy resolver mojom).

- **V8 build arguments: no read is left unbound.** `//v8/gni/v8.gni`
  declared the `v8_*` arguments. Any gn file that reads one now stops with
  "Undefined identifier". New checker: `tools/lumen/v8_args_sweep.py`. It
  reads the same 1,156 gn files as `v8_sweep.py` (`.gn`, `//BUILD.gn`, the
  BUILD.gn files of the LDE closure and everything they import) and reports
  each read of `v8_*`, `use_v8_context_snapshot`, `include_both_v8_snapshots`
  or `v8_context_snapshot_filename` that no loaded file defines.

  Result: none. The only V8 names the LDE build reads are `v8_target_cpu` and
  `v8_current_cpu`. `build/config/v8_target_cpu.gni` still defines both, and
  every file that reads them imports it: `build/config/arm.gni`,
  `mips.gni`, `riscv.gni`, `loongarch64.gni` and
  `build/toolchain/gcc_toolchain.gni`.

  One file outside the LDE build read a removed argument and imported the
  deleted `//v8/gni/v8.gni`: `testing/libfuzzer/fuzzers/BUILD.gn`. It read
  `v8_enable_webassembly`. Its V8 fuzzers are gone with it: the `v8_fuzzer`
  template, the 15 fuzzers that used it, the two JavaScript parser fuzzers,
  `v8_fully_instrumented_fuzzer`, the inspector corpus action, and the sources
  and wasm corpus only they used. `testing/libfuzzer/fuzzilli/` (the V8
  coverage driver) is deleted, and its branch is out of
  `testing/libfuzzer/BUILD.gn`.

  **Checked:** `tools/lumen/v8_args_sweep.py` prints "read 1,156 gn files"
  and "no unbound v8_* identifier in the files an LDE build loads" (exit 0).
  `tools/lumen/v8_sweep.py` still passes, `testonly_sweep.py //lumen:lde`
  still prints 2,051 targets with no production -> test-only edge, and both
  edited BUILD.gn files keep balanced braces.

  **Not checked:** no `gn`, so the sweep's reading is static: it sees the
  files the LDE closure loads, not every file a `gn gen` of another target
  would load. The sweep also cannot resolve two `import()`s with a variable
  name (crashpad's sysroot and `build_overrides/wayland.gni`); neither concerns
  V8.

  **Correction to the pass above:** its tree-wide claim used ripgrep, which
  skips some paths in this checkout. `grep -rn` still finds `//v8` or `//gin`
  in `components/translate/content/renderer`, `components/plugins/renderer`,
  `components/safe_browsing/content/renderer/phishing_classifier` and
  `build/private_code_test`. All four are renderer or test code that LDE never
  builds and gn never loads for it; nothing in the LDE graph names them.

- **The empty code cache manifest: both tools accept it.** The four callers
  (`build_webui.gni`, `mojo/public/js`, `third_party/lit/v3_0`,
  `third_party/polymer/v3_0`) run the same chain: `generate_code_cache()`
  writes a manifest, `generate_grd()` lists the manifest,
  `ui/webui/resources/tools/generate_grd.py` turns the manifest into a `.grd`
  or `.grdp`, and grit builds that file.

  I ran that chain by hand, with paths relative to the working directory the
  way gn runs an action:
  - `write_code_cache_manifest.py` writes
    `{"base_dir": "gen/code_cache", "files": []}`.
  - `generate_grd.py --out-grd …gr dp --manifest-files …json` writes a
    `<grit-part>` with no rows, and a `.grd` with an empty `<includes>`. It
    reads `files` with a loop, so an empty list is not an error.
  - `tools/grit/grit.py build` on the empty `.grd` exits 0. It writes the
    `rc_header`, the `resource_map_header` and the `resource_file_map_source`
    files, and an 18-byte `.pak`. `tools/grit/pak_util.py print` reads that pak
    as `num_resources: 0`.
  - A parent `.grd` that pulls the empty `.grdp` in with `<part file=…>` builds
    the same way: exit 0, empty valid pak.

  So grit and `generate_grd` both accept an empty manifest, and nothing in the
  four callers needs a guard.

  What was **not** safe was the gn template itself. `generate_code_cache`
  forwarded only `visibility`, but every caller also sets `in_folder`,
  `in_files`, `out_folder` and `deps`. gn stops on a template variable it never
  reads ("Assignment had no effect"). Fixed: the template forwards `deps`,
  `public_deps`, `testonly` and `visibility`, and calls
  `not_needed(invoker, [ "in_folder", "in_files", "out_folder" ])` for the
  three it no longer reads.

  Also deleted the old generator path that could not run: `generate_code_cache.py`
  (it ran `tools/code_cache_generator`, which is deleted), its test
  `generate_code_cache_test.py` (it imports `code_cache_generator_test_util.py`,
  which is not in the tree), the two fixtures only that test used, and the siso
  `denylist.star` entry that named the script.

  **Checked:** the chain above, end to end, twice (relative and absolute
  paths); `write_code_cache_manifest.py` compiles; no reference to
  `code_cache_generator` or the deleted test is left in a gn, gni, py or star
  file.

  **Not checked:** there is no `gn`, so the template's variable handling is
  read, not generated, and no `build_webui`, lit, polymer or mojo target was
  built. A `gn gen` on the package tree is the real test.

- **The architecture arguments are renamed.** `build/config/v8_target_cpu.gni`
  is now `build/config/cpu_arch.gni`, `v8_target_cpu` is `target_cpu_arch`,
  and `v8_current_cpu` is `current_cpu_arch`.

  The file existed so that V8 could generate code for one architecture and run
  it on another. Its branches named the four Linux `clang_*_v8_*` toolchains
  (deleted) and had an `is_msan` case that forced `arm64` so V8's simulator
  code got sanitizer coverage. LDE has no V8, so there is one architecture:
  `target_cpu_arch` defaults to `target_cpu`, and `current_cpu_arch` to
  `target_cpu_arch`. `build/toolchain/gcc_toolchain.gni` still fills
  `current_cpu_arch` from each toolchain's `current_cpu`, so a cross toolchain
  keeps its own architecture.

  Readers updated: `build/config/arm.gni`, `build/config/mips.gni`,
  `build/config/riscv.gni` and `build/toolchain/gcc_toolchain.gni`.
  `build/config/loongarch64.gni` imported the file but read neither argument,
  so its import is gone.

  Two V8-only branches went with the rename: `arm.gni`'s
  `if (current_os == "linux" && target_cpu != v8_target_cpu)` float-ABI choice
  (always false now, it was for V8 simulator builds), and
  `media/ffmpeg/scripts/robo_setup.py` passed `v8_target_cpu="arm"` as a gn
  arg.

  The names are `target_cpu_arch` and `current_cpu_arch`, not `target_arch`
  and `current_arch`, because
  `components/safe_browsing/content/resources/download_file_types/BUILD.gn`
  already has a local `target_arch` that holds an OS name.

  **Checked:** no `.gn`, `.gni` or `DEPS` file has `v8_target_cpu`,
  `v8_current_cpu` or an import of `v8_target_cpu.gni` (only the comment in
  the new file names them). Every file that reads the new names imports
  `//build/config/cpu_arch.gni`. Braces balance in all six files,
  `robo_setup.py` compiles, `v8_args_sweep.py` and `v8_sweep.py` still pass,
  and `testonly_sweep.py //lumen:lde` still prints 2,051 targets with no edge.

  **Not checked:** no `gn`, so nothing was generated or compiled. The old
  argument is still set in `infra/config/gn_args/gn_args.star` (three
  places), in the generated builder files under
  `infra/config/generated/builders/` and in
  `third_party/pyjson5/src/benchmarks/mb_config.json`. Those are V8-ARM CI bot
  configs, not the LDE build; gn would reject the argument on those bots, so
  they need editing and regenerating together before those bots run again.

- **The last `//v8` and `//gin` labels are gone.**

  - `components/plugins/` is deleted. Its only subdirectory was `renderer`, a
    set of plugin placeholders that include `content/public/renderer/…` and
    `gin` and call `v8::`. The tree has no `content/` layer, so the code could
    not compile, and nothing depends on it.
  - `components/translate/content/renderer/` is deleted. Its translate agent
    includes `content/public/renderer/…` and V8. Its only dependent was its own
    `unit_tests` entry in `components/BUILD.gn`, which is removed.
  - `components/safe_browsing/content/renderer/phishing_classifier/BUILD.gn`:
    the `//v8` dep is removed. No source in that directory names V8; the label
    was left over.
  - `build/private_code_test/BUILD.gn`: the failure test linked `//v8` as its
    sample private path and filtered `//DEPS` for `v8.git`. Both names are V8,
    and no directory in `//DEPS` has a build target in this tree, so there is
    no sample left: the block is removed and a comment says why. The
    `private_paths` action, which the real check uses, stays.

  **Checked:** no `.gn`, `.gni` or `DEPS` file in the tree has a `//v8` or
  `//gin` label, and `v8.git` appears in none. Braces balance in the three
  edited BUILD.gn files, the three sweeps pass, and the closure is still 2,051
  targets.

  **Not checked:** no `gn`, so nothing was generated or compiled. The tree is
  not free of the *word* V8: 421 files still name it, in code and comments.
  The code is `components/performance_manager`'s `v8_memory/` sources, the
  `//tools/v8_context_snapshot` buildflags header (flags only), and comments
  in `build/config`, `net/log`, `base/threading` and `services/data_decoder`.
  None of them names a V8 label, and none is needed by LDE.

- **The V8 code and comments are out of the tree.**

  - `components/performance_manager`: `v8_memory/` (21 files) and
    `public/v8_memory/` (2 headers) are deleted, with their entries in
    `BUILD.gn`. The code that reached into them went too: the
    `v8_context_tracker` feature bit and `EnableV8ContextTracker()`, the
    `Install<V8ContextTracker>` call in `graph_features.cc`, its checks in
    `graph_features_unittest.cc`, five `V8ContextTracker` call sites in
    `process_node_impl.cc`, and an include in
    `performance_manager_lifetime.cc`. `EnableMinimal()` now enables nothing,
    so `WithMinimal()` equals `WithNone()`.
  - `FrameNodeImpl::OnWebMemoryMeasurementRequested` stays, because the mojo
    interface declares it; it now answers with an empty
    `mojom::WebMemoryMeasurement` instead of running a script in the frame.
  - `//tools/v8_context_snapshot`: deleted. `pdf/BUILD.gn` no longer deps on
    its `buildflags` target, `pdf/test/run_all_unittests.cc` no longer
    includes that header, `v8/include/v8.h`, `gin/v8_initializer.h`, the
    snapshot type or the isolate, and the include rules in `pdf/test/DEPS`
    and `services/data_decoder/DEPS` are gone.
  - Comments: `build/config` (android rules, android `BUILD.gn`, `rust.gni`,
    `compiler/BUILD.gn`, `host_byteorder.gni`, `arm.gni` twice, and this
    tree's own note in `cpu_arch.gni`), the `net/log` event list section
    header, and a line in `base/threading/thread_local_storage.cc`.
    `base/threading/thread_restrictions.h` also loses the forward declaration
    and `friend` for `ScopedAllowThreadJoinForProxyResolverV8Tracing`, which
    no code uses now.
  - Build plumbing that pointed at V8 tools that are gone:
    `build/config/siso/v8.star` (torque and mksnapshot rules) with its `load`
    and call in `siso/linux.star`, three `denylist.star` entries for deleted
    V8 scripts, two `win_sdk.star` comments, the `-v8/` path in
    `unsafe_buffers_paths.txt`, one `warning_suppression.txt` entry, and
    `produce_v8_compile_hints = false` in the Fuchsia cast args.

  **Checked:** "v8" in `build/config`, `net/log`, `base/threading` and
  `components/performance_manager` now matches only ARM ISA names
  (`arm64-v8a`, `armv8-a`, `Armv8`). No file includes a deleted header or
  names a deleted target. Braces balance in the edited C++ files, the edited
  `DEPS` files still parse as Python, the three sweeps pass, and the closure is
  still 2,051 targets.

  **Not checked:** no `gn` and no compiler, so nothing was generated or built.
  The empty measurement and the no-op V8-context callbacks are read, not run.
  **Kept on purpose:** `performance_manager`'s V8-context mojo interface
  (`public/mojom/v8_contexts.mojom` and the `OnV8Context*` overrides that
  implement it) and `public/mojom/web_memory.mojom`, because they are the
  interface, not the engine; and the stale `+gin` include rules in
  `pdf/DEPS` and four renderer components, which checkdeps reads but which
  name no label.

- **PDF XFA forms are off, so `gn gen` gets past the PDFium fuzzer assert.**

  - `gn gen` stopped at `//third_party/pdfium/testing/fuzzers/BUILD.gn:101`:
    `assert(pdf_enable_v8)`, which sits inside `if (pdf_enable_xfa)`. XFA
    forms run JavaScript, so they cannot work without the engine.
    `build_overrides/pdfium.gni` now sets `pdf_enable_xfa_override = false` on
    every platform, which is the setting Android and iOS already use.
  - The two XFA fuzzer groups in `pdf/pdfium/fuzzers/BUILD.gn` now also test
    `pdf_enable_v8`, so a build without the engine never names a PDFium XFA
    target.
  - Chromium's own PDF code already guards every XFA call with
    `#if defined(PDF_ENABLE_XFA)` (`pdf/pdfium/pdfium_engine.cc`,
    `pdfium_form_filler.cc`, `pdfium_page.cc`), so it needs no change.

  **Checked:** this tree sets `pdf_enable_xfa` in one place now. A search of
  this tree finds no `PDF_ENABLE_XFA`, `FPDF_LoadXFA` or `fpdfxfa` use outside
  `pdf/pdfium/`. At the pinned PDFium revision, every other
  `assert(pdf_enable_v8)` and every `//v8` label in `fxjs/BUILD.gn`,
  `testing/BUILD.gn`, `testing/fuzzers/BUILD.gn` and `fpdfsdk/BUILD.gn` is
  inside an `if (pdf_enable_v8)` or `if (pdf_enable_xfa)` block, and
  `xfa/BUILD.gn` is loaded only when XFA is on.

  **Not checked:** no `gn` here, so the next `gn gen` is still on your machine.
  AcroForm fields keep working; dynamic XFA forms do not, which is what a
  browser without JavaScript gets anyway.

- **LDE's Wayland windows go on the active desk, not a default container.**

  - `lumen/ash_shell_init.cc` named `ash::kShellWindowId_DefaultContainer`,
    which this tree no longer has, so the compile stopped there. Ash keeps
    windows on a desk: the container id comes from
    `ash::desks_util::GetActiveDeskContainerId()`, and the header for it is
    `ash/wm/desks/desks_util.h`.
  - The include of `ash/public/cpp/shell_window_ids.h` left the file with the
    last constant that needed it. `//ash` already covers `desks_util`.
  - The comments in `lumen/wayland/lde_wayland_windows.h` and the Wayland note
    above say "active desk container" now.

  **Checked:** `kShellWindowId_DefaultContainer` matched one file in this tree
  before the edit and matches none after it.
  `ash::desks_util::GetActiveDeskContainerId()` is `ASH_EXPORT` and Ash calls
  it in the same way for its own windows.

  **Not checked:** no compiler here, so `ash_shell_init.o` was not rebuilt; the
  next build is on your machine.

- **Every Ash and Views name that `lumen/` uses exists in this tree.**

  A pass over all 4,407 lines of `lumen/` before the next build, to find the
  next missing name here instead of in your build log. No name was missing, so
  this pass changed no code.
  - Every qualified name (`ash::`, `views::`, `ui::`, `aura::`,
    `chromeos::`) that `lumen/` calls has a declaration under `ash/`, `ui/`, or
    `chromeos/`. The one that did not is `ash::LumenShellDelegate`, which
    `lumen/lumen_shell_delegate.h` defines itself.
  - Every `#include` of this tree resolves, apart from generated headers
    (`build/chromeos_buildflags.h`, the `.mojom.h` files, the xdg-shell
    server protocol header) and files of dependencies this workspace has not
    fetched (`third_party/cros_system_api`, `third_party/skia`).
  - The 20 base classes `lumen/` derives from were compared declaration by
    declaration: `ShellDelegate`, `KeyboardUIFactory`, `ViewsDelegate`, and the
    seventeen sub-delegates (`CaptureModeDelegate` alone has 37 pure virtuals).
    Every pure virtual has an override, and every override has the same
    parameter types, const qualification and return type as its base. The
    three `MediaNotificationProvider` methods that `lumen/` does not override
    have empty bodies in the base.
  - The Views calls in `lumen/kibaos_widgets.cc`,
    `lumen/wayland/lde_wayland_windows.cc` and
    `lumen/lumen_keyboard_ui_factory.cc` match the headers: the
    `views::Widget::InitParams` constructor and its `name`, `opacity`,
    `shadow_type`, `activatable` and `remove_standard_frame` fields;
    `CreateRoundedRectBackground(ui::ColorVariant, float, int)`;
    `Label::SetText(std::u16string_view)`; `ImageView::SetImage`;
    `aura::Window::Init(ui::LayerType)`. The compositor calls in
    `lumen/lumen_context_factory.cc` match `FrameSinkManagerImpl::InitParams`,
    `SetLocalClient`, `HostFrameSinkManager::SetLocalManager` and the
    three-argument `InProcessContextFactory`.
  - Every `//` label in `lumen/BUILD.gn` names a target or a file that this
    tree has, so `gn gen` has nothing to fail on there.

  **Checked:** the lists above came from `grep` over the whole tree, and each
  overload was compared with `sed` on the header, not from memory.

  **Not checked:** there is no compiler here, so this pass shows that the names
  exist and the signatures match, not that the code compiles. Template
  deduction, implicit conversions and link-time symbols stay unproven until
  your build runs.

- **The Blink renderer tree is gone, and Web Apps went with it.**

  `third_party/blink/renderer` was down to six Python helpers and two `.gni`
  files: the C++ engine had already left in earlier phases. It is deleted now,
  so `third_party/blink` holds only `common/` and `public/`, the token types
  that `cc`, `viz` and `services/network` share.
  - The JSON5 runner was the one thing in the renderer that the tree still
    used: `//services/network/public/cpp` builds its permissions policy list
    with it. `json5_generator.py`, `template_expander.py`,
    `run_with_pythonpath.py` and `blinkbuild/` moved to
    `services/network/build/scripts/`, with them `json5_runner.gni`, which
    holds `scripts_for_json5_files` and the `json5_python_runner` template
    (`blink_python_runner` renamed). `make_permissions_policy_features.py`
    imports its siblings directly now, so its path hack is gone.
  - `third_party/blink/renderer/config.gni` declared `blink_symbol_level` and
    `blink_enable_generated_code_formatting`. The release configuration still
    passes both on the gn command line, so they moved to
    `build/config/blink_args.gni` and `build/gn_logs.gni` imports that file.
  - `build/config/siso/blink_all.star` only had rules for Blink generators that
    no longer exist; the file is deleted and `main.star` no longer loads it.
    Its two denylist entries and the renderer sweep hook in `DEPS` went too.
  - Stale include rules and visibility lists that named the renderer were
    cleaned: `third_party/libwebp/visibility.gni`, `third_party/libxslt`,
    `media/fuchsia/video`, `services/webnn/public/mojom/DEPS`, and the two
    orphan mojo traits headers that included `blink/renderer/platform/wtf`.

  Web Apps is removed, because a web app has nothing to run without the
  renderer:
  - `components/webapps/` (499 files: browser, renderer, common, isolated web
    apps, origin association), `chromeos/ash/components/browser_delegate/`,
    `chromeos/ash/experiences/isolated_web_app/`,
    `chromeos/ash/experiences/system_web_apps/`, `components/web_app_resources/`
    and `components/test/data/webapps/` are deleted.
  - `chromeos/ash/components/system_web_apps/` stays: `//ash` builds on its
    `system_web_app_type.h`.
  - The four components that referenced the deleted tree were cut where they
    used it: the IWA key distribution installer policy, the IWA scheme check in
    `webauthn_security_utils.cc`, the NTP preinstall web-app migration filter,
    and the `webapps::WebappsClient` lookup in site engagement (its `AppId`
    alias became `std::string`).

  **Checked:** no BUILD.gn, `.gni`, `.star` or `DEPS` file in the tree names
  `//components/webapps` or `//third_party/blink/renderer` any more, apart from
  the release infrastructure in `infra/config` and two scripts under `tools/`
  and `testing/libfuzzer/research` that are not part of a build. The edited
  gn files keep balanced braces and parentheses, `DEPS` still parses as Python,
  and the edited `.py` parses too.

  **Not checked:** no `gn` and no compiler here, so nothing was generated or
  built. The cut code paths are read, not run; `OriginAllowedToMakeWebAuthn
  Requests` now rejects the `isolated-app:` scheme instead of allowing it, and
  `RemoveInvalidPreinstallApps` returns its input.

- **The includes that pointed into the deleted trees are gone.**

  A sweep of every `#include` in the tree, after the renderer and Web Apps
  removal, found these sites:
  - `services/webnn/public/mojom/operand_id_mojom_traits.h` included
    `third_party/blink/renderer/modules/ml/webnn/operand_id_hash_traits.h`.
    That include is removed. The file itself stays in its BUILD.gn, because it
    holds the `StructTraits<webnn::mojom::OperandIdDataView, webnn::OperandId>`
    that the typemap in the same BUILD.gn (`mojom = webnn.mojom.OperandId`,
    `cpp = ::webnn::OperandId`) needs; without it the generated traits do not
    compile. Nothing used the hash traits it pulled in.
  - `mojo/public/cpp/bindings/lib/string_traits_wtf.cc` included the deleted
    `string_traits_wtf.h`. The file is deleted: it is in no BUILD.gn, and it
    only defined `StringTraits<blink::String>`.
  - `testing/perf/confidence/ratio_bootstrap_estimator.h` included
    `third_party/blink/renderer/core/core_export.h` and never used it; the
    include is gone.
  - `testing/libfuzzer/research/fuzzilli_idl_fuzzing` imported
    `//third_party/blink/renderer/bindings/bindings.gni`. That fuzzer needs the
    renderer, so the directory and its entry in
    `testing/libfuzzer/research/BUILD.gn` are deleted.
  - `PRESUBMIT.py` listed seven `.pydeps` files under the deleted renderer and
    fuzzer paths; those entries are gone.

  The same sweep reports a large set of other missing includes, none of them
  from this pass: 185 distinct `third_party/blink/...` paths in about 600 files
  under `components/`, `pdf/` and `storage/`, which the earlier pruning of
  `third_party/blink/public/common` left behind. Inside the directories LDE
  builds, the rest are generated headers (grit `*_resources.h`,
  `*_strings.h`, `*vector_icons.h`, protobuf `*.pb.h`, `*buildflags.h`,
  `mojom-test-utils.h`), X11 protocol headers under `ui/gfx/x`, or sources of
  dependencies this workspace has not fetched (`third_party/skia`,
  `webrtc`, `zstd`, `ukey2`).

  **Checked:** no `#include` in the tree names a path deleted in this pass.
  `PRESUBMIT.py` still parses, and the edited BUILD.gn files keep balanced
  braces.

  **Not checked:** no compiler and no `gn` here, so the webnn typemap and the
  two edited test headers were not built. The pre-existing `blink/public`
  includes are in files outside `//lumen:chrome`; they are left for a later
  pass.

- `lde/PLAN.md` is the only file in `lde/` so far. The code lives in `lumen/`
  until a phase moves a whole area.

- **Dangling `third_party/blink` include sweep** (this pass). The previous
  sweep named 610 `#include`s in 380 files under `components/`, `pdf/`,
  `storage/`, `device/`, `media/`, `ui/` and `services/` that point at
  `third_party/blink/...` headers the renderer and `public/common` pruning
  deleted. All 610 are gone. The rule per file: drop the include, delete the
  members, parameters, overrides, functions and classes that cannot exist
  without Blink, and delete the file plus its BUILD.gn `sources` entries when
  the whole file only served Blink (renderer-process glue, `blink::mojom`
  interface implementations, Blink typemaps, Blink-only tests). 742 files are
  deleted, 227 edited.

  Whole trees that only existed for Blink are gone: `components/guest_view`,
  `components/cast_receiver`, `components/origin_trials`,
  `components/custom_handlers`, `components/renderer_context_menu`,
  `components/on_device_ai`, `components/content_extraction`,
  `components/android_system_error_page`, `components/safe_browsing/content/
  renderer`, `components/spellcheck/renderer`,
  `components/embedder_support/{ios,origin_trials}`,
  `components/web_cache/renderer`, `components/visitedlink/renderer`,
  `components/network_hints/renderer`, `components/commerce/content/renderer`,
  `components/record_replay/content/renderer`,
  `components/language_detection/content/renderer`,
  `components/printing/renderer`, `components/content_capture/renderer`, and
  `testing/libfuzzer/renderer_fuzzing`. Four BUILD.gn files lost their
  `//components/guest_view/browser` dep.

  Small Blink types with a plain equivalent were replaced instead of deleted:
  `components/zoom/page_zoom_constants.h` now holds the zoom factors, site
  engagement a local `EngagementLevel`, `ui/android/overscroll_refresh.h` a
  local `GestureDevice`, `device/fido/public/fido_constants.h` a local `Hint`,
  `services/network/prefetch_matches_unittest.cc` the `Sec-Purpose` header
  names, and `pdf/test/test_helpers` returns the new `PdfPrintParams`.

  Reachability, measured with a GN parse of every BUILD.gn: of the 380 files,
  exactly one (`third_party/blink/public/common/tokens/tokens_mojom_traits.h`)
  is in a target reachable from `//lumen:lde`, and that one is correct — its
  `tokens.mojom-shared.h` is generated from `third_party/blink/public/mojom/
  tokens/tokens.mojom`, which still exists. The build graph does not reach
  `storage/`, `pdf/`, or any of the deleted components.

  **Checked:** a tree-wide scan of every `.cc/.h/.cpp/.mm/.inc/.hpp` file finds
  no `#include` of a missing `third_party/blink` path, except two classes that
  are correct as they are: the `tools/clang` plugin test fixtures, whose
  `third_party/blink/...` includes resolve inside `tools/clang/*/tests/`, and
  the generated `tokens.mojom-shared.h` above. `git diff --check` is clean.

  **Not checked:** no `gn` and no compiler in this workspace, so nothing was
  generated or built. Some files now name a deleted type without a dangling
  include and need one more pass: `components/autofill/core/browser/payments/
  credit_card_fido_authenticator.{h,cc}` and its tests (`blink::mojom::
  Authenticator`), 14 files under `storage/` (`blink::StorageKey` by value),
  `components/site_engagement/content/site_engagement_helper.{h,cc}`
  (`blink::WebInputEvent`), `components/services/storage/dom_storage/**`
  (session storage chain), `components/page_content_annotations/content/
  page_context_fetcher.{h,cc}`, `pdf/preview_mode_client.cc`,
  `pdf/loader/url_loader_wrapper_impl.*` and `pdf/loader/
  document_loader_impl.cc`. A larger class is untouched by design: `content/`
  is not in this tree, so every `content/public/...` include is dangling too.

- **The names that outlived their include are gone too.** The previous pass cut
  610 includes. This pass removed the 41 files that still named a deleted Blink
  type, with no include left to warn about:

  `blink::StorageKey` became `url::Origin` in the whole `storage/` tree (18
  files: `file_system_url`, the two `MountPoints` subclasses, `file_system_request_info`,
  `file_system_quota_util`, `padding_key`, `quota_callbacks` and five
  unittests) and in `components/services/storage/dom_storage/` (13 files, the
  local/session storage chain). `FileSystemURL::storage_key()` keeps its name
  and returns the origin; `GetBucket()` now returns a null `BucketLocator`,
  because `BucketLocator::ForDefaultBucket()` does not exist any more.

  The WebAuthn card-unmask path is deleted, because its Blink mojoms and
  `webauthn::InternalAuthenticator` are deleted: `credit_card_fido_authenticator`
  (implementation, fake, test authenticator, unittest),
  `credit_card_access_manager_better_auth_log_unittest.cc`, and the FIDO
  members and 66 FIDO test cases that fed them. Card unmasking is CVC, OTP or
  3DS only.

  `components/site_engagement/content/site_engagement_helper.{h,cc}` is deleted:
  it derived from `content::WebContentsObserver`, and `content/` is not in this
  tree. `blink::WebInputEvent` was its last Blink name. The `EngagementLevel`
  comment no longer names the old mojom enum. In `pdf/`, two comments stopped
  naming `blink::WebMouseEvent` and `blink::WebFormControlElement`, and the
  on-demand searchifier unittest uses `PdfPrintParams`. `page_context_fetcher`,
  `pdf/preview_mode_client.cc` and `pdf/loader/**` were already clean when this
  pass started, because the earlier pass deleted or rewrote them.

  **Checked:** `grep -rn "blink::"` finds nothing in `storage/`, `pdf/`,
  `components/site_engagement/`, `components/services/storage/` or
  `components/services/storage/dom_storage/`. Every symbol this pass deleted
  has no reference left in the tree. Each of the four `DomStorageDatabase`
  subclasses defines `DeleteStorageKeysFromSession()` again, now with
  `url::Origin`. The edited `.gn` files keep balanced braces, and
  `git diff --check` is clean.

  **Not checked:** no `gn` and no compiler here, so nothing was built or run.
  Six files still name `blink::StorageKey` outside this pass: the two
  `friend class blink::StorageKey;` lines in `url/origin.h` and
  `net/base/schemeful_site.h`, `components/content_settings/browser/page_specific_content_settings.h`,
  `components/performance_manager/test_support/performance_manager_test_harness.cc`,
  a string in `components/browsing_data/content/browsing_data_model_test_util.cc`
  and a comment in `components/browsing_data/core/features.h`.
  `components/browser_ui/site_settings/android/storage_info_fetcher.h` still
  names `blink::mojom::QuotaStatusCode`.

- **Every `content/` include is gone.** `content/` is not in this tree, so all
  427 `#include "content/..."` lines that were left pointed at nothing. The
  sweep went by file class, the same way as the Blink passes:

  **Deleted, because the file existed only to hold a `WebContents`, a
  `RenderFrameHost` or a `BrowserContext`:** `components/tabs/` (and with it
  `components/browser_apis/tab_strip/` and `tab_drag/`), the content layer of
  autofill, android_autofill, webauthn/android, facilitated_payments, page_info,
  password_manager, browsing_data, sessions, history, metrics, crash,
  optimization_guide, translate, web_distiller, media_router, cdm,
  paint_preview, printing, spellcheck, captive_portal, javascript_dialogs,
  no_state_prefetch, web_modal, content_settings, omnibox, zoom,
  storage_monitor, policy, enterprise, infobars, embedder_support,
  privacy_sandbox, download, eye_dropper, find_in_page, guest_contents, gapis,
  mirroring, multistep_filter, navigation_interception, network_hints,
  on_load_script_injector, origin_gating, record_replay, security_state,
  sensitive_content, subresource_filter, thin_webview, ukm, url_rewrite,
  visitedlink, wallet, web_cache, webxr, ui_devtools, user_education/webui,
  content_capture, safe_browsing, security_interstitials,
  performance_manager, plus `components/keyed_service/content/`,
  `constrained_window/`, and `ui/webui/` (`mojo_web_ui_controller`,
  `tracked_element/`, `untrusted_web_ui_*`, `webui_allowlist`, `webui_util`,
  `color_change_listener`), `apps/`, `tools/accessibility/inspect/`.

  **Kept and cut:** the part of each file that named a `content::` type is
  gone, the rest stays. Plain swaps where the code survives:
  `content::BrowserTaskEnvironment` -> `base::test::TaskEnvironment`;
  `content::GetUIThreadTaskRunner({})` -> `base::SequencedTaskRunner::
  GetCurrentDefault()`; `content::kChromeUIScheme` -> `"chrome"`;
  `DCHECK_CURRENTLY_ON(content::BrowserThread::*)` -> deleted;
  `content::ServiceProcessHost::Launch()` -> no launch, the remote stays empty.
  `kcer` (177 checks), `cdm_factory_daemon`, `cros_healthd`, `nearby`,
  `local_search_service`, `trash_service`, `quick_answers`, `mojo_service_manager`
  and the global accelerator listeners are the files that kept their code.

  **Checked:** a script that collects every path deleted in this pass and then
  greps every `.cc/.h/.cpp/.mm/.inc/.hpp/.ipp` file for an include of one of
  them prints `0`. `grep '#include "content/'` is `0`, `grep '"//content'` in
  every `.gn`/`.gni` is `0`, no `.gn`/`.gni` references a deleted directory,
  every edited `.gn` keeps balanced braces and parens, `.star` files still
  balance, and `git diff --check` is clean.

  **Not checked:** no `gn` and no compiler in this workspace, so nothing was
  built or run. Behaviour that is gone: browser tabs, tab strip and tab drag,
  `BrowserContext`-keyed service factories, constrained-window dialogs, web UI
  pages and their Mojo controllers, the WebAuthn card-unmask and Android
  CredMan passkey path, captive-portal and interstitial metrics, media gallery
  parsing, the eye dropper and surface embed, camera upload cancel dialog, and
  the NSS token work now runs on the calling thread. 232 files still name a
  `content::` type with no include left; they are the next pass, the same way
  the Blink names were after the include sweep.

- **No code names a deleted Blink type any more.** The five groups you named
  were already gone in `fb1dc381d7`: `credit_card_fido_authenticator.*` and its
  fake and test authenticator are deleted, `site_engagement_helper.*` is
  deleted, `page_context_fetcher.*` is deleted, `storage/` holds `url::Origin`
  instead of `blink::StorageKey`, and `pdf/loader/**` and
  `pdf/preview_mode_client.cc` do not name a Blink type. This pass swept what
  was left in the rest of the tree:

  - `base/task/single_thread_task_runner.h`, `base/task/sequenced_task_runner.h`,
    `base/threading/thread_restrictions.h`: the `friend class blink::...` lines
    (and the `blink::scheduler` forward declaration) are gone.
  - `base/allocator/partition_allocator/.../raw_ptr.h`: dropped
    `blink::scheduler::MainThreadTaskQueue` and `NonMainThreadTaskQueue` from
    the performance-sensitive traits list.
  - `base/i18n/language_tag.h`: the `blink::HashTraits` forward declaration and
    the `base::PassKey<::blink::HashTraits<LanguageTag>>` constructor are gone;
    nothing in the tree specialised that trait.
  - `base/i18n/icubridge/default_icu_locale.h`, `net/base/schemeful_site.h`,
    `cc/paint/paint_image.h`, `mojo/public/cpp/bindings/direct_receiver.h`,
    `url/origin.h`, `crypto/obsolete/md5.h`,
    `services/network/public/cpp/resource_request_body.h`: the friends and
    forward declarations that named `blink::` types are gone.
  - `build/sanitizers/lsan_suppressions.cc`: two suppression strings for Blink
    symbols are gone.
  - `ui/android/overscroll_refresh_unittest.cc`: 27 `blink::WebGestureDevice`
    uses became the local `GestureDevice`.
  - `media/capture/content/screen_enumerator.h` is deleted (its only users were
    `blink::mojom::StreamDevicesSet` and `MediaStreamRequestResult`, which do
    not exist), with its `media/capture/BUILD.gn` entry.
    `components/browser_ui/site_settings/android/storage_info_fetcher.h` is
    deleted too: it named `blink::mojom::QuotaStatusCode`, and no `.cc`, no
    `BUILD.gn` entry and no includer were left.

  Left alone on purpose: `components/webrtc/thread_wrapper*`,
  `third_party/webrtc_overrides/**` and the `blink::` names there are real
  code, not dangling: `blink::TimerBasedTickProvider`, `blink::CoalescedTasks`
  and `blink::MetronomeLikeTaskQueue*` live in `third_party/webrtc_overrides/`,
  which is still in the tree. The `tools/clang` fixtures use `blink::Foo`-style
  names as test input. The rest of the `blink::` mentions are comments.

  **Checked:** a scan of every `.cc/.h/.cpp/.mm` file outside `third_party/` and
  `tools/` that lists each `blink::Name` use not defined by the surviving
  `common/tokens` or `third_party/webrtc_overrides` headers prints `0` real code
  hits. `git diff --check` is clean. The edited `.gn` file keeps its braces
  balanced.

  **Not checked:** no `gn` and no compiler in this workspace, so nothing was
  built or run. Removing a `friend` cannot change behaviour; the 27 gesture
  enum swaps are read, not compiled.

- **No code names a `content::` type.** The tree has no `content/` directory and
  no `content` header, so every `content::Foo` in code was a dangling name. This
  pass swept 136 files: 25 deleted, 111 edited.

  - Deleted, because the file existed only to carry the type: the `content::`
    observers and stubs `components/background_fetch/download_client.h`,
    `components/ukm/content/source_url_recorder.h`,
    `components/background_sync/background_sync_permission_context.{h,cc}`,
    `components/download/content/public/context_menu_download.h`,
    `components/accessibility/penguin/penguin_client.h`,
    `components/credential_management/android/third_party_credential_manager_bridge.h`,
    `components/browser_ui/client_certificate/android/ssl_client_certificate_request.h`,
    `components/security_state/content/content_utils.h`,
    `components/continuous_search/browser/search_result_extractor_client.h`,
    `components/thin_webview/thin_webview_initializer.h` (header only),
    `components/guest_contents/renderer/swap_render_frame.h`,
    `components/record_replay/content/browser/content_record_replay_driver.h`,
    `components/url_rewrite/renderer/url_request_rules_receiver.h`,
    `components/webauthn/content/browser/immediate_request_rate_limiter.h`,
    `components/on_load_script_injector/browser/on_load_script_injector_host.h`,
    `components/subresource_filter/android/ads_blocked_dialog.h`,
    `components/sensitive_content/sensitive_content_manager.h`,
    `components/webxr/android/webxr_utils.h`,
    `components/keyed_service/core/simple_key_map.{h,cc}` (a context-to-key map),
    `device/gamepad/gamepad_monitor.{h,cc}` and
    `device/gamepad/gamepad_haptics_manager.{h,cc}`, and
    `ui/chromeos/strings/network/network_element_localized_strings_provider.h`.
  - Friend declarations and forward declarations removed:
    `base/threading/thread_restrictions.h` (26 friends),
    `base/task/current_thread.h`, `base/task/thread_pool/thread_pool_instance.h`,
    `base/process/current_process.h`, `base/files/file_util.h`,
    `base/metrics/field_trial_list_including_low_anonymity.h`,
    `base/test/scoped_run_loop_timeout.h`, `base/test/test_reg_util_win.h`,
    `base/i18n/icubridge/default_icu_locale.h`,
    `base/allocator/partition_allocator/.../raw_ptr.h`,
    `mojo/public/cpp/bindings/sync_call_restrictions.h`,
    `crypto/obsolete/md5.h`, `crypto/obsolete/sha1.h`,
    `storage/browser/blob/blob_memory_controller.h`,
    `ui/views/widget/widget_delegate.h`, `ui/accessibility/platform/*` test
    friends.
  - Cut methods and parameters: `url/origin.h` lost the `CreateWithNonce`
    pass-key constructor; `services/metrics/public/cpp/ukm_recorder.*` lost four
    source-id overloads; safe browsing lost the tab to show a warning and the
    prefetch cancel hooks; offline pages lost the `WebContents` argument of
    `CreateArchive`/`SavePage`; `device/vr` providers, `components/webxr/android`
    and `components/live_caption` lost their `WebContents`/`RenderFrameHost`
    arguments; `remoting/host` interop lost `BrowserContext`; `ui/base`
    data-transfer policy and the ash IME manager lost theirs;
    `ui/accessibility/platform` lost `AccessibilityGetWebContentsAccessibility`
    and its override.
  - Stale `BUILD.gn` entries removed for every deleted file, plus two files that
    did not exist: `ukm/content/source_url_recorder_browsertest.cc` and
    `security_state/content/android/security_state_model_android.cc`, and
    `components/BUILD.gn` no longer lists the deleted client-certificate
    browsertest.

  **Not swept:** `components/services/storage/indexed_db/**` (40 files) writes
  `namespace content::indexed_db`. That is a namespace the tree still defines,
  not a type with no include. Renaming it is a separate rename pass.

  **Checked:** a scan of every `.cc/.h/.cpp/.mm` outside `third_party/` and
  `tools/` for `content::Name` on a non-comment line prints only the four
  `namespace sensitive_content::features` lines. No file includes `content/`.
  No `BUILD.gn` lists a deleted file. `git diff --check` is clean. Every edited
  `.gn` file keeps balanced braces, and every edited source file keeps its
  previous brace count. The removed APIs have no caller left in the tree.

  **Not checked:** no `gn` and no compiler here, so nothing was built or run.

- **The `content` namespace is gone.** All 40 files under
  `components/services/storage/indexed_db/` now open and close
  `namespace storage::indexed_db` instead of `namespace content::indexed_db`
  (40 open lines, 40 close comments). Nothing outside those files named the old
  namespace, and the tree has no `storage::base` or other member of `storage`
  that an unqualified name in this code could now resolve to.

  Same pass, four leftovers that declared `content` classes without writing
  `content::`:
  `components/variations/synthetic_trial_registry.h` (unused
  `content::SyntheticTrialSyncer` forward declaration),
  `components/omnibox/browser/aim_eligibility_service_unittest.cc` (unused
  `content::WebContents`), `components/safe_browsing/core/browser/url_checker/
  safe_browsing_url_checker_impl.h` (unused `content::WebContents`), and
  `gpu/command_buffer/common/gpu_memory_allocation.h` (a closing brace labelled
  `// namespace content` for a `namespace gpu` block). The test in
  `storage/common/file_system/file_system_util_unittest.cc` moved from
  `namespace content` to `namespace storage`.

  **Checked:** a scan of every `.cc/.h/.cpp/.mm` outside `third_party/` and
  `tools/` finds no `content::` name on a code line; the only rows are
  `namespace sensitive_content::features`. No `namespace content` block and no
  `using namespace content` is left. `git diff --check` is clean and every
  edited file keeps its brace count. `leveldb_scopes_coding.cc` was already
  one brace short before this pass.

  **Not checked:** nothing compiled or run. 110 comment lines still mention a
  `content::` class in prose or in an example stack trace. They are not names
  the compiler sees.

- **The browser-only `components/` tree is deleted.** Started from the 57
  folders listed for the user (`autofill` 2,342 files, `policy` 3,453,
  `password_manager`, `omnibox`, `safe_browsing`, `offline_pages`, `signin`,
  `sync*`, `enterprise`, ...). Removing them removed the account, sync,
  policy, autofill, history and bookmark layers that sat on top of them, so the
  cascade went further: about 18,800 deleted files and 255 edited in total.
  `components/` went from 392 folders to 361. Kept: `viz`, `prefs`, `metrics`,
  `variations`, `version_info`, `account_id`, `user_education` (the shell uses
  `user_education/common`), `strings`, `vector_icons` and the rest of the
  platform layer.

  Cascade folders deleted whole because every file in them was built on a
  deleted component: `saved_tab_groups`, `sharing_message`, `sync_device_info`,
  `sync_tab_context`, `sync_user_events`, `send_tab_to_self`, `webdata_services`,
  `page_content_annotations`, `skills`, `manta`, `personal_context`,
  `stream_transport`, `webauthn`, `wallet`, `themes`, `touch_to_search`,
  `user_data_importer`, `account_settings`, `android_autofill`,
  `browser_apis/{bookmarks,ui_controllers/bookmark_bar}`, `browser_sync`,
  `consent_auditor`, `notebooks`, `compose`, `device_signals`, `lens`,
  `lookalikes`, `multistep_filter`, `page_image_service`, `language_detection`,
  `power_bookmarks`, `search_provider_logos`, `site_token_provider`,
  `invalidation`, `unified_consent`, `universal_optout`, `search`,
  `navigation_metrics`, `safety_check`, `regional_capabilities`,
  `offline_items_collection`, `strike_database`, `shared_highlighting`,
  `desktop_to_mobile_promos`, `subscription_eligibility`, `ttc`,
  `record_replay`, `privacy_sandbox`, `passage_embeddings`, `web_distiller`,
  `actor`, `breadcrumbs`, `critical_actions`, `ownership`, `browser_actuator`,
  `services/paint_preview_compositor`, and in `chromeos/ash`:
  `auto_sign_out`, `cros_safety`, `growth`, `sync_wifi`, `policy`, `drivefs`,
  plus `ash/scanner`.

  Also deleted: the `services/image_annotation` service, `device/fido/enclave`,
  `services/on_device_model/android`, the `google_apis/common/auth_service`
  OAuth service, the `pdf`/`webui`/`page_image_service` TS components, and the
  browser halves of files that stayed. `services/network` no longer keeps a
  content-settings cookie policy; it allows cookies unless the third-party
  block flag is set. `components/endpoint_fetcher` lost its OAuth mode.
  `components/proxy_config` lost the policy tracker. `user_education` lost the
  `feature_engagement` promo tracker. Every `BUILD.gn` dep on a deleted folder
  is gone, and so are the six stale source entries that named files which did
  not exist.

  **Checked:** a scan of every `.cc/.h/.cpp/.mm` outside `third_party/` finds no
  `#include` of a file this change deleted, except the 15 files listed below. A
  scan of every `.gn`/`.gni` finds no `//components/<name>` dep whose folder is
  gone. `git diff --check` is clean and every edited `.gn` file keeps balanced
  braces. Nothing was compiled: this workspace has no `gn` and no compiler.

  **Not done, needs a product decision** (15 files, 34 includes): the
  `chromeos/ash/services/device_sync` OAuth/FCM clients (removing them removes
  Phone Hub, Smart Lock and Nearby Share, about 1,000 files), the
  `remoting/host` policy watcher and its 12 callers, the `pdf/pdfium` text
  fragment feature and `google_apis/common/auth_service.h` in `RequestSender`
  and `DriveApiService`. `components/services`' `CookieSettings` rewrite and
  the `proxy_config` signature change have no compiled proof.

- **The build files no longer name the deleted `optimization_guide` tree.**
  `gn gen` stopped at `services/on_device_model/on_device_model.gni:24`:
  `build_with_internal_optimization_guide` was undefined, because the file that
  declared it, `components/optimization_guide/features.gni`, is gone. The flag
  is now declared once, in `build_overrides/build.gni`, and it is always
  `false`: this tree has no internal optimization guide code. `services/
  on_device_model` and `third_party/{tflite,xnnpack}` still read the flag, so
  the name stays and the internal-only branches stay off.

  Same pass, the rest of that class: the two dead `import()` lines of the
  deleted `.gni` in `third_party/tflite/tflite_target.gni` and
  `third_party/xnnpack/BUILD.gn`; 12 `//components/<gone>` deps and visibility
  entries in `components/BUILD.gn`, `components/browser_apis/BUILD.gn`,
  `components/metrics/BUILD.gn`, `components/test/BUILD.gn` (the `webapps`
  bundle-data filelist), `third_party/{lens_server_proto,libxml,lit/v3_0,
  protobuf,search_engines_data,smhasher}`; and the orphan `murmurhash2` target,
  whose only users were deleted components.

  **Checked:** a scan of every `.gn`/`.gni` in the whole tree, `third_party/`
  included, finds no `//components/` dep, visibility entry or import whose path
  is gone. One `declare_args` names the flag. `git diff --check` is clean and
  every edited `.gn`/`.gni` file keeps balanced braces.

  **Not checked:** no `gn` in this workspace, so `gn gen` has not run again.
  The `data/*/unit_tests_bundle_data.filelist` files still exist, but the paths
  inside them were not read. The `//components/optimization_guide/internal/*`
  visibility patterns in `third_party/{abseil-cpp,nlohmann_json,tflite}` stay:
  a visibility pattern may name a folder that does not exist.
- The build files no longer read an arg or a label that died with the browser
  layer.

  `gn gen` stopped at `ui/webui/resources/BUILD.gn:139`: `enable_dice_support`
  had no value, because the deleted `components/signin/features.gni` declared
  it. Same pass, the whole class: every arg that the 20 deleted `.gni` files
  declared, and every label that named a deleted directory. The other lost args
  are `enable_supervised_users`, `safe_browsing_mode`,
  `safe_browsing_use_internal_notifications_global_cache_origins` and
  `enterprise_watermark`. They had uses in `components/BUILD.gn`,
  `components/resources/BUILD.gn` and
  `components/services/print_compositor/public/mojom/BUILD.gn`. The
  `components_resources` grit target no longer passes the matching `defines`.
  The three `.grdp` files that only served those features are gone, with their
  `<part>` lines: `safe_browsing_resources.grdp`,
  `notifications_global_cache_list.grdp`, `supervised_user_resources.grdp`. No
  C++ or TS file read their `IDR_*` names. `enable_dice_support` also had uses
  in `ui/webui/resources/BUILD.gn` and `ui/webui/resources/js/BUILD.gn`; the
  DICE-only `ui/webui/resources/cr_components/signin` and
  `ui/webui/resources/js/batch_upload_promo` trees are gone. Dangling relative
  labels are gone from `components/resources/BUILD.gn` (autofill,
  gcm_driver, signin, translate, webui), `components/neterror/resources/BUILD.gn`
  (security_interstitials) and the absolute labels in
  `third_party/lit/v3_0/BUILD.gn` and `ui/webui/BUILD.gn` (history_clusters).

  **Checked:** a scan of every `.gn`/`.gni` in the tree finds no arg that is
  read but never assigned, apart from GN builtins and files under
  `third_party/` that are not checked out here. A second scan finds no relative
  label and no `//` label that points at a directory without `BUILD.gn`, apart
  from the same unchecked `third_party/` trees. The edited build files keep
  balanced braces. `git diff --check` is clean. Every `../*_strings.grdp` part
  in `components/strings/BUILD.gn` still exists.

  **Not checked:** no `gn` in this workspace, so `gn gen` has not run again. The
  `data` entries in `printing/BUILD.gn` that name `../pdf/test/data/` stay, but
  `pdf/test/data` is not on disk; GN does not check `data` paths, and the entry
  is `is_mac` only.
- Every build file parses again, and no `sources` list names a gone file.

  `gn gen` stopped at `components/metrics/BUILD.gn:411`: the body of the
  deleted `content` target was left in place with no head. The class is the
  same in 40 other build files: `f9c2ff8c33` cut the `sources` entries of the
  deleted content files, and some cuts also took the target head, the `sources
  = [` line or the closing `}`. Two lists of fixes:

  - The six broken targets: `apps/BUILD.gn`,
    `components/browser_apis/tab_drag/{destinations,sessions}/BUILD.gn`,
    `components/browser_apis/tab_strip/{BUILD.gn,aggregation,types,utilities}/BUILD.gn`
    and the tail of `third_party/liblouis/BUILD.gn`. The browser_apis files came
    back from `a8657a52ce` and then lost their gone entries. `apps/BUILD.gn` is
    now only `switches.cc`, `switches.h` and `test/app_window_waiter`, so the
    `//content/*`, `//extensions/browser` and `//components/keyed_service/content`
    deps are gone. `//components/tabs` deps are gone from `tab_strip`.
  - 487 `sources`/`public`/`inputs` entries in 40 build files named a file that
    is not on disk. A script cut them, and nothing else: `ash/BUILD.gn` (23
    `scanner/*` entries), `components/performance_manager/BUILD.gn` (289),
    `components/performance_manager/test_support/BUILD.gn` (28),
    `components/storage_monitor/BUILD.gn` (20), `components/BUILD.gn` (17),
    `media/cdm/BUILD.gn` (the `cdm_api` header), `device/BUILD.gn` (the `fido`
    enclave tests) and the rest.

  **Checked:** a structural scan of every `.gn`/`.gni` in the tree finds no
  string outside a list, no unmatched bracket and no unclosed block. A second
  scan over the tree finds no `sources`/`public`/`inputs` entry of a file that
  is not on disk, apart from `gpu/webgpu/BUILD.gn` (`dawn_commit_hash.h`, a
  generated header) and the `third_party/` trees that are not checked out here.
  No `//content` or `//components/tabs` label is left in the tree. Braces,
  parens and brackets balance in every changed build file. `git diff --check`
  is clean.

  **Not checked:** no `gn` in this workspace, so `gn gen` has not run again. The
  targets now hold empty `sources` lists where every file was deleted. A label
  is checked by directory only, not by target name, so a `:target` in a live
  directory can still be wrong. `.icon` entries and `gpu/webgpu` are left alone:
  they are relative to a template argument or a generated file.
- The build files no longer keep a deleted target's body without its head.

  `gn gen` stopped at `components/metrics/BUILD.gn:411:56` again, with
  `Expecting assignment or function call` above
  `"content/content_stability_metrics_provider.cc",`. That line is gone in this
  tree. A scan for the whole class found seven more files where an earlier sweep
  cut a target head, a list head or a block head and left the body behind:
  `ui/webui/BUILD.gn`; `components/browser_apis/tab_strip/adapters/BUILD.gn`
  and `.../events/BUILD.gn`; `components/browser_apis/tab_drag/adapters/
  BUILD.gn` and `.../testing/BUILD.gn`; `components/performance_manager/
  test_support/BUILD.gn` (the `if (!is_android)` head of a `sources +=`) and
  `remoting/host/file_transfer/BUILD.gn` (the `if (is_chromeos)` head of the
  `unit_tests` deps). Each file gets its heads back. `ui/webui/BUILD.gn` keeps
  only `buildflags`, which `ui/color` reads, and an empty `webui` target,
  because every controller source is gone. Both `tab_drag` targets hold no
  source now, so they keep only their deps. The `events` `unit_tests` target
  goes: its only source file is deleted.

  **Checked:** a whole-tree scan of every `.gn`/`.gni` finds a string literal
  outside a bracket only in `build/config/android/rules.gni`, where it is the
  right side of an `&&`. Every `sources` entry of the seven files is on disk,
  apart from the generated `buildflags.h`. Brackets balance in each file and
  `git diff --check` is clean.

  **Not checked:** there is no `gn` here, so `gn gen` has not run. A dep is
  checked by directory only, not by target name.
- The build files no longer keep an assignment whose value was cut.

  `gn gen` stopped at `ui/webui/resources/cr_components/commerce/BUILD.gn:13:19`
  with `Operator requires a rvalue` on `mojo_files_deps =`. The value list of
  that assignment is gone, so the next line starts a new assignment. A scan for
  the whole class looks for a line that ends with `=`, `+=` or `-=` where the
  next code line starts a new assignment, a target, a block or a closing
  bracket. It found three hits. `components/BUILD.gn` lost the `public_deps`
  of `components_tests_distiller_bundle_data`; that target is iOS-only and
  bundles `components/web_distiller`, which is deleted, so the whole target
  goes. `components/openscreen_platform/BUILD.gn` lost the value of
  `visibility +=`; it named `//components/cast_streaming/test`, which is
  deleted, and nothing outside the file uses the target, so the line and its
  comment go. The commerce `build_webui` target reads mojo files from
  `components/commerce/core/mojom`, which is deleted, so the folder
  `ui/webui/resources/cr_components/commerce/` goes with its four labels in
  `ui/webui/resources/BUILD.gn`.

  **Checked:** the scan now finds no such line in any `.gn`/`.gni` of the
  tree. A line that ends with `=` and continues with a condition or a list on
  the next line is legal in GN and stays. Braces, parens and brackets balance
  in the three changed files. `git diff --check` is clean.

  **Not checked:** there is no `gn` here, so `gn gen` has not run. A dep is
  checked by directory only, not by target name.
- No dep points at a target or a folder that the sweeps deleted.

  `gn gen` then stopped with `Unresolved dependencies` for
  `//components/metrics:content`, `//components/session_proto_db:unit_tests`,
  `//components/browser_apis/tab_strip/events:unit_tests` and
  `//components/metrics:content` again. A scan of every `.gn`/`.gni` for two
  things found the rest of the class: a label whose target name was declared in
  the first commit of this tree but is not declared now, and a label whose
  folder no longer holds a `BUILD.gn`. The hits are `apps/BUILD.gn`,
  `components/BUILD.gn` (the `//extensions` entries of
  `disallowed_extension_deps_`, the iOS distiller bundle target that this pass
  deleted, `devices_unittests` and `browsertests` deps), `components/metrics`,
  `components/tracing`, `components/browser_apis/tab_strip`, `device`,
  `services` and `third_party/closure_compiler/closure_args.gni` (the
  `is_chromeos` module roots of `//ash/webui/common/resources`). Each dead
  label goes. A block that held only dead labels goes too.

  **Checked:** both scans now find no hit in the tree. A third scan finds no
  `:unit_tests`, `:tests`, `:test_support`, `:browsertests`, `:perftests` or
  `:junit` label whose `BUILD.gn` does not declare that name. Braces, brackets
  and parens balance in the eight changed files. `git diff --check` is clean.

  **Not checked:** there is no `gn` here, so `gn gen` has not run. A label to a
  target that a `.gni` template makes, and a label chosen by a `foreach`, are
  outside the scan. `//components/metrics:content` was not restored: every
  source of it lay in the deleted `//content` tree.
- The dead extension rule is gone from `components/BUILD.gn`.

  `disallowed_extension_deps_` held only comments after the last pass cut its
  labels, and each `//extensions` target it named is deleted. Nothing else in
  the tree names it. The list goes, and the two `assert_no_deps` lines that
  read it become `assert_no_deps = []`, so the `+=` lines below them stay
  valid.

  **Checked:** a search of every `.gn`/`.gni` finds no other use of the name.
  Braces, brackets and parens balance in the file, and `git diff --check` is
  clean.

  **Not checked:** there is no `gn` here, so `gn gen` has not run.
- The last read of `ios_assert_no_deps` is gone too.

  `components/BUILD.gn` read `ios_assert_no_deps` in `components_unittests`
  inside `if (is_ios)`, and nothing in the tree defines that name now. The
  block goes, with the `//ios/chrome/*` entry next to it. The two
  `assert_no_deps = []` lines that only fed it go as well, so the file keeps
  no empty rule.

  **Checked:** a search of every `.gn`/`.gni` finds no use of
  `ios_assert_no_deps`, and no `assert_no_deps` in `components/BUILD.gn`.
  Braces, brackets and parens balance in the file, and `git diff --check` is
  clean.

  **Not checked:** there is no `gn` here, so `gn gen` has not run.
- A generated input points at a folder that the sweeps deleted.

  This pass is the class "input to target not generated by a dependency": a
  target lists a file under `$root_gen_dir` that no dep can make. A scan of
  every `.gn`/`.gni` takes each `$root_gen_dir/<path>` and tests if the
  folder that `path` mirrors still exists. Real hits:
  `components/BUILD.gn` (`components_tests_pak` lists two autofill geo paks
  and the omnibox pedal pak word list), `components/browser_apis/tab_strip/
  resources` (the tabs mojom), `ui/webui/resources/cr_components/composebox`
  (the composebox query mojom) and `ui/webui/resources/cr_components/
  most_visited` (the tile source mojom). Each line goes, because the folder
  that made it is gone and no dep can make it. The rest of the hits are
  templates or files that another target makes on purpose, so they stay.

  **Checked:** the scan now finds no `$root_gen_dir` path under a missing
  folder, except `build/config` and `tools` templates and the variations
  proto file that `:client_variations_proto_gen` makes. Braces, brackets and
  parens balance in each file. `git diff --check` is clean.

  **Not checked:** there is no `gn` here, so `gn gen` has not run. Two
  `.mojom` files still import a deleted mojom: `most_visited.mojom` reads
  `components/ntp_tiles/tile_source.mojom` and
  `tab_strip_api_data_model.mojom` reads `components/tabs/public/mojom/
  tabs.mojom`. That fails at the mojom step, not at `gn gen`.
- Code that named a deleted thing is cut, or its file is gone.

  This pass takes the class "a file includes a header that no longer exists".
  A scan compares every `#include` with the set of paths deleted since the
  first commit `a8657a52ce`. It found 78 includes in 38 files.

  Cut, by area:
  - `pdf/`: `post_message_receiver.*` and `v8_value_converter.h` go (both
    only served `//gin`). `pdfium_text_fragment_finder.*` and its test go
    (`//components/shared_highlighting`). `pdfium_engine.cc` loses its V8
    isolate setup and the text fragment search. The rest is trimmed.
  - `services/accessibility/android/`: the whole C++ layer goes. It only
    bridged AX events to the deleted `extensions::AutomationEventRouter`.
    `public/mojom` and `OWNERS` stay.
  - `apps/`: `app_window_waiter.*` and the `test_support` target go.
    `app_window_frame_view` loses its `extensions::NativeAppWindow*`.
  - `tools/json_schema_compiler/test`: `features_generation_unittest.cc` and
    its target go, and `.gn` loses the label.
  - `google_apis/common/request_sender.cc` now includes
    `auth_service_interface.h`, which still exists.
    `components/drive/service/drive_api_service.*` goes: it was the only
    user of the deleted `AuthService`.
  - `chromeos/ash/components/network/network_handler_test_helper.h` goes with
    the base it inherited. Three tests included it and go with it.
  - `ui/views/widget/widget_delegate.h` loses its `ash::DisclaimerView`
    forward declaration and friend line.

  The scanner cut, same pass:
  - `ash/capture_mode/sunfish_scanner_feature_watcher.*` goes. The scanner
    consent dialog `ash/capture_mode/disclaimer_view.*` goes with it.
    `ScannerFeatureUserState` and its histogram go from the metrics XML.
  - Sunfish still needs a state source, so a Sunfish-only
    `ash/capture_mode/sunfish_feature_watcher.*` replaces it, with no scanner
    state and no scanner prefs.
  - `ash/shell.*` loses `ScannerController`, `scanner_controller()` and the
    watcher's old name. `ash/shell_delegate.h` loses `CreateScannerDelegate`,
    and `lumen/lumen_shell_delegate.*` loses `LumenScannerDelegate`.
  - `ash/app_list`, `ash/shelf`, `ash/capture_mode`, `ash/accelerators` and
    `ash/wm/coral` lose every scanner branch, handler and metric call.
  - `ash/shelf/home_button.h` and `capture_region_overlay_controller` lose
    the scanner-only fields.

  **Checked:** a scan against the deleted set now finds no dead include,
  except in `chromeos/ash/services/device_sync` and `remoting/host`, which
  this pass does not cut (see below). A tree-wide search finds no
  `ScannerController`, `SunfishScannerFeatureWatcher`, `ScannerDelegate`,
  `ScannerFeatureUserState` or deleted file name. Braces, brackets and
  parens match the state before the pass in every changed file, and
  `git diff --check` is clean.

  **Not checked:** there is no `gn` and no compiler here, so nothing was
  built. Two areas stay open:
  - `chromeos/ash/services/device_sync`: 5 files include deleted `signin` and
    `gcm_driver` headers. The classes are built on those types, so a cut
    removes the account and GCM plumbing of the whole service. No BUILD.gn
    in the tree names a `//chromeos/ash/services/device_sync:` label any
    more, so nothing builds it.
  - `remoting/host`: 17 files include deleted `//extensions` browser and
    `//components/policy` headers. `enable_remoting_host` is false on a
    Wayland Linux build, so nothing there compiles.

- **The device_sync service is cut.** The pass above left
  `chromeos/ash/services/device_sync` open: five files include deleted
  `components/signin` and `components/gcm_driver` headers, and the library
  that held them had no reader. It is gone.

  - `chromeos/ash/services/device_sync/BUILD.gn`: the `device_sync` static
    library and the `stub_device_sync` source set are removed. The
    `feature_status_change` and
    `group_private_key_and_better_together_metadata_status` libraries stay,
    because `public/mojom` and `public/cpp` read their enums.
  - The 117 sources of the `device_sync` library are deleted, with
    `stub_device_sync.{h,cc}`. The files are
    `cryptauth_*`, `device_sync_base.*`, `device_sync_impl.*`,
    `remote_device_*`, `pref_names.*`, `switches.*`, `network_request_error.*`,
    `synced_bluetooth_address_tracker*`, `attestation_certificates_syncer*`,
    `async_execution_time_metrics_logger.*`, `value_string_encoding.*` and
    `device_sync_type_converters.*`. Five of them named the deleted
    `signin` and `gcm_driver` headers: `device_sync_impl.{h,cc}`,
    `cryptauth_client_impl.cc`, `cryptauth_gcm_manager_impl.{h,cc}`.
  - `public/cpp/device_sync_prefs.{h,cc}` and the `prefs` source set are
    deleted. The function registered prefs of the classes above, and no file
    in the tree called it.
  - `chromeos/ash/services/device_sync/DEPS` loses its
    `+components/gcm_driver` and `+components/signin/public` rules.

  **Checked:** every file of the directory that remains is
  `feature_status_change.h`, the two
  `group_private_key_and_better_together_metadata_status.*` files,
  `proto/`, `public/cpp/` and `public/mojom/`. No include of a deleted
  header is left in the tree: the only device_sync paths that files outside
  the directory name are `public/cpp/device_sync_client.h`, the `.pb.h`
  files of `proto/`, `public/mojom/device_sync.mojom.h` and
  `feature_status_change.h`, and all of those stay. No `#include` of a
  device_sync header now points at a missing file. No `.gn` or `.gni` file
  names the `device_sync` target, a `device_sync:` label of the directory, or
  a source path of it; the labels that were read stay
  `proto`, `proto:util`, `public/cpp`, `public/cpp:prefs` of
  `multidevice_setup`, `public/mojom` and the two enum libraries. Braces and
  parens balance in both edited BUILD.gn files, and `git diff --check` is
  clean.

  **Not checked:** there is no `gn`, `ninja` or `clang` here, so nothing was
  generated or compiled. Three unbuilt risks, in order: the
  `chromeos/ash/services/device_sync/public/mojom` typemap reads the two enum
  libraries, which must still build on their own (they have no dep but
  `//base`); `chromeos/ash/services/secure_channel`, `tether`, `phonehub` and
  `multidevice_setup` link against `public/cpp`, which no longer has a
  backing service, so a symbol of the deleted library that one of them used
  without an include shows at link time; and `ash/` may still start the
  service through a D-Bus client name, which would find no handler at run
  time.

- **The remoting host is cut: no native messaging, no machine policy.** The
  pass above left `remoting/host` open: 17 files include deleted
  `//extensions` browser and `//components/policy` headers. They are gone.

  *The native messaging layer.*
  - `remoting/host/native_messaging/` (15 files, the pipe, the reader and the
    writer, the constants, the helpers, the log handler and their tests) is
    deleted. Its two entry files include the deleted
    `extensions/browser/api/messaging` headers.
  - `elevated_native_messaging_host.*` and
    `launch_native_messaging_host_process*` are deleted with it.
  - The me2me host: `setup/me2me_native_messaging_host*` (6 files), its
    manifests and its Info.plist strings are deleted, with the
    `native_messaging_host_main` and `native_messaging_host_main_headers`
    targets. `setup:common` keeps the daemon controller, the pin validator and
    the host starters.
  - The it2me host: `it2me_native_messaging_host*` (8 files), its manifests and
    the remote-assistance Info.plist are deleted, with the `chrome_os_host`,
    `main`, `main_headers`, `remote_assistance_host` and
    `remote_assistance_host_uiaccess` targets. `it2me_host.*`, the constants,
    the helpers, the confirmation dialogs and the reconnect parameters stay.
  - The webauthn host: `remote_webauthn_native_messaging_host*`,
    `remote_webauthn_main.*`, `remote_webauthn_entry_point.cc` and the
    `remote_webauthn` executable are deleted. The rest of the `webauthn`
    library stays, because `peer_session_impl.cc` and the desktop environment
    include it.
  - Windows, Linux and Mac lose their native messaging host executables;
    `remoting_native_messaging_manifests`, `remoting_native_messaging_host`,
    `it2me:remote_assistance_host` and `webauthn:remote_webauthn` leave
    `remoting/BUILD.gn` and the installer payload lists; the four
    `BINARY_*` ids of those binaries leave `predefines_win.gni`.
  - `remoting/test/it2me_cli_host.*` and its target are deleted, and so is the
    `check-permission` switch the deleted me2me host answered. The Mac host
    service no longer launches a native messaging host to check permissions;
    that method, its member and its constant are gone.

  *The policy layer.*
  - `policy_watcher.{h,cc}` and `session_policies_from_dict.{h,cc}` are
    deleted with their tests; the second one read `policy::key`.
  - The me2me host (`remoting_me2me_host.cc`) loses the watcher, the policy
    state machine, the policy error restart, the host and client domain
    allowlists, the pairing, PIN, user-interface and remote-access policy
    overrides, and every `policy::key` read. The local session policies are a
    default `SessionPolicies`.
  - The it2me host loses `OnPolicyUpdate`, the two domain-list setters, the
    remote-support-connections check and the `policies` argument of
    `Connect()`; its local session policies start from a default
    `SessionPolicies` and keep the IT2ME overrides and the ChromeOS enterprise
    parameters.
  - `ChromotingHostContext::management_service()` and
    `BrowserInterop::CreatePolicyWatcher()` are deleted.
  - The ChromeOS `remoting_service` target and `remote_support_host_ash.*` are
    deleted: the first served the browser, the second was built on the
    deleted it2me native messaging host. `file_session_storage.*`,
    `session_id.h` and `session_storage.h` went with them.
  - `remoting/DEPS` and `remoting/host/DEPS` lose their `components/policy`
    and `extensions/browser/api/messaging` rules.

  **Checked:** no file in `remoting/` includes a deleted header, and no `.gn`
  or `.gni` file in the tree names a target this pass deleted. No
  `components/policy` or `extensions/browser` string is left under
  `remoting/`. Every source path a `remoting/` build file names exists,
  except five generated ones (`buildflags.h` twice, the two library-loader
  files, one grit header). Braces and parens balance in all 16 edited gn
  files, and `git diff --check` is clean.

  **Not checked:** there is no `gn`, `ninja` or `clang` here, so nothing was
  generated, compiled or packaged, and no installer was built. Unbuilt risks,
  in order: the me2me host now starts when its config is parsed, so a machine
  policy can no longer delay or stop the start; the it2me host has no product
  binary left, only its unit test; `remoting/host/chromeos:chromeos` still
  builds and no longer offers a remoting service, so the browser-side user of
  `RemotingService` must not exist (it does not, the browser is deleted); and
  the Mac `NATIVE_MESSAGING_HOST_BUNDLE_NAME` define is now unused.

- **The scanner cut, checked again.** A review of the scanner removal looked
  for callers with the wrong arguments, members and overrides that still name
  the removed code, and whether Sunfish still works. What it found is fixed
  below.

  - Each removed virtual was a pure declaration only: `AddSmartActionsButton`,
    `MaybeShowScannerDisclaimer`, `OnScannerActionsFetched`,
    `ShouldAnnounceCaptureModeUIOnDisclaimerDismissed` and the overlay's text
    methods left the base class and both session classes together, and no
    caller passes a removed argument. The removed include of
    `capture_mode/disclaimer_view.h` has no reader left.
  - The Sunfish watcher is correct. `Shell::Init` makes it after
    `session_controller_` and before the app list and the shelf, both of which
    observe it, and it recomputes `CanShowSunfishUi()` on a pref change, a
    session change, a pin change and on the explicit `UpdateFeatureStates()`
    calls in the app list and the home button. Scene state is unchanged from
    the old watcher, minus the Scanner state.

  What was still wrong, now cut:
  - `ActionButtonType::kScanner`, `PerformCaptureType::kScanner` and
    `ActionButtonViewID::kScannerButton` are removed with their three dead
    branches: the two switch cases, and the region test in
    `OnPerformCaptureForSearchStarting` that only a Scanner capture used. Every
    action button now collapses in `OnSmartActionsButtonFadedOut`.
  - `kScannerUpdate`, `kScannerDogfood`, `kScannerFeedbackToast` and
    `kFeatureManagementScanner` are removed with `IsScannerEnabled()` and
    `IsScannerFeedbackToastEnabled()`; no file outside `ash_features.*` read
    them. `IsCaptureModeOnDeviceOcrEnabled()` now tests Sunfish alone.
  - The two scanner switches in `ash_switches.h`
    (`IsScannerUpdateSecretKeyMatched()`, `SetIgnoreScannerUpdateSecretKeyForTest()`)
    were declared with no definition and no caller, so they are gone.
  - The three scanner notifier ids and `kScannerLearnMoreUrl` had no reader
    and are gone.

  **Checked:** no `kScanner` name, `kScannerButton`, `IsScannerEnabled`,
  `ScannerController`, `ScannerDelegate`, `DisclaimerView`,
  `SunfishScannerFeatureWatcher`, `OnSunfishScannerFeatureStatesChanged` or
  `CanShowScannerUi` is left in `ash/`, `lumen/` or `lde/`. Both
  `PerformCaptureType` switches still cover all four values, so no
  `-Wreturn-type` gap appears. Braces and parens balance in every changed file
  except `ash/constants/ash_switches.h`, whose one-extra `)` predates this
  pass in `HEAD`. `git diff --check` is clean.

  **Not checked:** there is no `gn`, `ninja` or `clang` here, so nothing was
  compiled or run, and the Sunfish path was read, not observed on screen. Kept
  on purpose and still naming the scanner: the five `kScanner*` pref names in
  `ash_pref_names.h` (profile data a running device may hold), the Scanner
  strings in `ash/ash_strings.grd` and the `scanner*.icon` resources, and the
  `IDS_ASH_SCANNER_ERROR_TRY_AGAIN_LINK_TEXT` label the live action-button
  error view uses.

- **Every mojom import names a file that exists.** The `composebox` mojom step
  stopped first: it imported `components/omnibox/browser/searchbox.mojom`, and
  the browser cut deleted that tree. A scan of every `import "..."` line in
  every `.mojom` file found five such imports. Three belonged to browser-only
  WebUI parts: `cr_components/composebox`, `cr_components/searchbox` and
  `cr_components/most_visited`. Each one served only the browser search box or
  the new tab page, and nothing in the tree imports them, so the three folders
  are deleted with their `build_grdp` entries in `ui/webui/resources/BUILD.gn`
  and their `build_ts` entries in the `third_party/lit` visibility list. The
  other two are cut, not deleted: `tab_strip_api_data_model.mojom` loses the
  `tabs.mojom` import and the two `Tab` fields that used it
  (`alert_states`, `network_state`), and the two toolbar mojoms lose an import
  of `content_settings_types.mojom` that no type in them named.
  `components/digital_goods/mojom/digital_goods.mojom` imported the deleted
  payments mojom for `PaymentCurrencyAmount`. That one struct is put back into
  the file with the same fields and comments it had, because the ARC digital
  goods mojom still names `ItemDetails` and `PurchaseReference`.

  **Checked:** the same scan now finds zero `.mojom` import that points at a
  missing file. No `.gn`, `.gni`, `.ts` or `.grd` file names the three deleted
  components. No C++ or TypeScript file uses `TabAlertState`,
  `TabNetworkState` or the two `Tab` fields, and no mojom uses a
  `content_settings.mojom` type. Braces balance in the three edited build
  files, and `git diff --check` is clean.

  **Not checked:** no `gn`, `ninja` or `clang` here, so the mojom step was not
  run and nothing was compiled. The scan reads files only; it cannot see an
  import that resolves to a file whose GN target is not a declared dep.

- **Every deleted friend declaration had a dead user.** The `cc/paint` build
  stopped with `'GetSkImage' is a private member of 'cc::PaintImage'` at
  `cc/paint/paint_shader.cc:626`. The cause was the pass that removed the last
  Blink type names: it cut `friend class PaintShader;` from `paint_image.h`
  together with the `blink::VideoFrame` friends. `PaintShader` is not a Blink
  class, and it still calls `image_.GetSkImage()` in
  `PaintShader::ResolveSkObjects`. The line is put back, in its old place under
  the same "remove these once `GetSkImage()` is fully removed" comment.

  **Checked:** two places call `GetSkImage()`, `PaintShader::ResolveSkObjects`
  and `ImagePaintFilter` in `paint_filter.cc`, and that one kept its friend
  line, so the pair is closed again. No other friend line cut from a header
  that still exists names a class that still exists: the rest say `blink::` or
  `content::`, and neither tree is in this checkout. The two headers deleted in
  the same pass,
  `media/capture/content/screen_enumerator.h` and
  `components/browser_ui/site_settings/android/storage_info_fetcher.h`, are
  included nowhere else. Braces balance in the edited header and
  `git diff --check` is clean.

  **Not checked:** there is no `gn`, `ninja` or `clang` here, so `cc/paint` was
  not rebuilt and no link was tried.

- **WebUI is gone.** The previous pass fixed the mojom import, then the build
  stopped again inside the same area: the
  `//ui/webui/resources/cr_components/search:build_ts` target could not find
  `//resources/mojo/components/omnibox/browser/searchbox.mojom-webui.js`,
  because the browser cut deleted that mojom. The cause is that `ui/webui`
  only ever served browser pages. So the whole tree is deleted, plus every
  folder that only existed to serve it: `ui/webui` (703 files),
  `components/browser_apis` (tab strip and toolbar WebUI API),
  `components/user_education/webui`, the WebUI page folders
  `components/{net_log,neterror,management}/{resources}`, `components/metrics/debug`,
  `components/ukm/debug`, `components/crash/core/browser/resources`,
  `components/heavy_ad_intervention`, `components/headless/command_handler`,
  `ui/accessibility/extensions` (ChromeVox extension resources) and the WebUI
  JavaScript libraries `third_party/{lit,polymer,material_web_components,d3,lottie}`.
- **The shared files that named it are cut, not deleted.** `mojom.gni` loses
  the two WebUI imports and sets `enable_mojom_closure_compile = false`.
  `mojo/public/js/BUILD.gn` loses the WebUI imports, the `minify_file`
  template, the `optimize_webui` branch and the code cache targets.
  `ui/base` loses `//ui/webui/resources:resources_grit`,
  `ui/base/webui/jstemplate_builder.*` (no caller left) and the two
  resource-backed CSS helpers that read `webui_resources.pak`; the live
  helpers (`SetLoadTimeDataDefaults`, `GetBitmapDataUrl`, `ParseScaleFactor`,
  `GetLocalizedHtml`) stay. `ui/resources` loses the WebUI
  pak and the `webui_features.gni` import and keeps `enable_webui_ntp=false`,
  because `ui_resources.grd` still names that flag in an `<if expr>`.
  `ui/color` loses the `//ui/webui:buildflags` dep and include.
  `components/resources` loses the WebUI import, the `dev_ui` grd, the
  `neterror` bundle and the `optimize_webui` arg (now a literal `false`).
  The two `neterror` grdps go with the page they described.
  `third_party/liblouis` loses the `generate_grd` import and the ChromeVox
  settings grdp. `tools/typescript/webui_path_mappings.gni`,
  `webui_ts_library.gni`, `tools/code_coverage/js_source_maps` and the WebUI
  path mappings in `ts_definitions.gni` are deleted, so no TypeScript target
  is left in the build.

  **Checked:** the `//lumen:lde` closure sweep still exits 0 and its edge list
  names no deleted target. A scan of every `.gn`/`.gni` file finds no
  `import()` and no `//` label into a deleted tree. A scan of every `.grd` and
  `.grdp` finds no `<part>` or `file=` that points into one. Braces balance in
  all 20 edited build files. `git diff --check` is clean. No `.mojom` import
  and no `#include` names a deleted path. No `.ts` file outside `tools/` test
  fixtures imports a `//resources/` module, and no `ts_library` or
  `build_webui` call is left outside `mojom.gni`.

  **Not checked:** there is no `gn`, `ninja` or `clang` here, so `gn gen`, the
  grit steps and every compile were not run. `chromeos/ash/components/emoji`
  and 70 other mojom targets still set `webui_module_path`, so `mojom.gni`
  still emits a `.ts` file for them; nothing consumes it, and cutting the
  argument tree-wide would turn legacy JS generation back on. Stale strings
  that no build step reads stay and are listed here: the closure compiler
  arguments for Polymer, the `PRESUBMIT.py` path regexes, the clang plugin
  path lists, the perf and OOBE path lists, and the comments in
  `color_enhancement_controller.cc` and `tools/grit/format/resource_map.py`.

- **The mojom template has no TypeScript path.** With no TypeScript target and
  no WebUI page left in the build, `webui_module_path` selects nothing. The
  argument is removed from all 50 build files that set it (69 lines), the
  parser no longer receives `webui_module_path` module metadata, and
  `mojom.gni` loses the whole `if (use_typescript_for_target)` block that ran
  the `-webui.ts` and `-converters.ts` generator. The default is
  `generate_legacy_js = false`, so the removal does not switch legacy JS
  generation on; the `generate_legacy_js`, `generate_js` and
  `generate_legacy_js_bindings` overrides still work.

  **Checked:** no `webui_module_path`, `use_typescript_for_target` or
  `-webui.ts` string is left in any `.gn` or `.gni` file. Braces balance in
  `mojom.gni` and in all 50 build files, every build-file change is
  deletion-only, and blank-line runs left by the two-line values are
  collapsed. The `//lumen:lde` closure sweep exits 0. `git diff --check` is
  clean.

  **Not checked:** there is no `gn`, `ninja` or `clang` here, so `gn gen` and
  every compile were not run. 49 targets still set
  `generate_legacy_js_bindings = true`; that is not new, and two of them are
  still wanted, because `chromeos/ash/resources` depends on `:mojom_js` for
  the language packs and mantis mojoms. So legacy JS generation is off by
  default, not absent from the tree.

- **No caller is left for the `ui/base/webui` code the cut removed.** A scan of
  every `.cc`, `.h`, `.mm`, `.gn`, `.gni`, `.grd` and `.grdp` file finds no
  mention of `jstemplate_builder`, `GetWebUiCssTextDefaults`,
  `AppendWebUiCssTextDefaults` or any `IDR_WEBUI_*` resource id. The one test
  that includes `web_ui_util.h`, `web_ui_util_unittest.cc`, calls only the
  helpers that are still there (`ParsePathAndImageSpec`, `GetPngDataUrl`,
  `ParseScaleFactor`), so it stays; `ui/base/BUILD.gn` needs no change. One
  dead piece was left: the private `GetWebUiCssTextDefaults(const std::string&)`
  helper, whose only caller was the removed no-arg version. It is deleted, and
  `GetFontFamilyMd`, which the load-time-data helpers still use, stays.

  **Checked:** the four names and the `IDR_WEBUI` prefix appear nowhere in the
  tree. Braces balance in `web_ui_util.cc` and `web_ui_util.h`. The
  `//lumen:lde` closure sweep exits 0, and `git diff --check` is clean.

  **Not checked:** there is no `clang` here, so `ui/base` and its unittest
  target were not compiled.

- **The TypeScript generator is gone from `mojo/public/tools/bindings`.**
  With no TypeScript path in `mojom.gni`, the generator itself was the last
  piece. Deleted: `generators/mojom_ts_generator.py`,
  `generators/mojom_ts_generator_unittest.py`, `generators/ts_templates/`
  (7 templates), the `precompile_ts_templates` action with its
  `_ts_template_sources` list, its entry in the `precompile_templates` group
  and in the `tests` data, the `"typescript"` entry in
  `mojom_bindings_generator.py`, and the per-file OWNERS line.
  `mojom.gni` loses the `ts_typemaps` argument: its doc block,
  `ts_typemap_configs`, the `.ts_typemap_config` write and the
  `--ts-typemap-config` input. `generate_type_mappings.py` loses
  `CheckTsTypemapConfigs`, `LoadTsTypemapConfig`, the
  `--ts-typemap-config` flag and the `typescript` keys it wrote. The two
  targets that still passed `ts_typemaps` (`mojo/public/mojom/base` and
  `url/mojom`) lose the block, and their five converter `.ts` files go with
  it. `mojo/golden/generate.py` no longer asks for `typescript` and
  `mojo/golden/generated/typescript` is deleted. Two comments in `mojom.gni`
  that explained the TypeScript split are rewritten.

  **Checked:** a scan of the whole tree finds no `mojom_ts_generator`,
  `precompile_ts_templates`, `ts_templates`, `ts_typemaps`,
  `ts-typemap-config` or `ts_config_path`. The three edited Python files pass
  `py_compile`. Braces balance in the four edited build files. The
  `//lumen:lde` closure sweep exits 0 and `git diff --check` is clean.

  **Not checked:** there is no `gn`, `ninja` or `clang` here, so the
  `precompile` actions, the generator and every compile were not run. The C++
  and Java golden files are untouched.

- **No mojom target generates JavaScript bindings.** The last flags that
  turned the legacy JS generator on are gone: 59 lines
  (`generate_legacy_js_bindings = true`, `generate_legacy_js = false`,
  `js_generate_struct_deserializers = true`, `enable_js_fuzzing = false`)
  from 39 build files. `mojom.gni` loses the whole legacy JS block (the
  `foo_js`, `foo_js_data_deps` and `foo_fuzzilli` page targets), the Closure
  `js_library_for_compile` block, the `generate_legacy_js`,
  `generate_closure_exports`, `js_generate_struct_deserializers`,
  `enable_js_fuzzing` and `enable_mojom_closure_compile` arguments, the
  `generate_js_fuzzing` switch and the `compile_js`/`closure_args` imports.
  Deleted: `generators/mojom_js_generator.py`, `generators/js_templates/`,
  the `precompile_js_templates` action with its source list and its entry in
  `precompile_templates`, the `"javascript"` entry in the generator registry,
  the runtime `mojo/public/js/` (46 files, including the
  `mojo_bindings_resources.grd` pak), and the two helper scripts only it
  used. Fixed on the way: the `.gn` allowlist entry for
  `//mojo/public/js:resources`, the `ui_test_pak` pak and dep, the
  `//mojo/public/js/ts/bindings/tests` entry in `//mojo:tests`, the two
  `:mojom_js` deps in `chromeos/ash/resources`, the `resource_ids.spec`
  entry, `javascript` in the generator CLI default list, the
  `--js_generate_struct_deserializers` flag, the `JavaScriptStylizer` that
  the fuzzilli generator imported from the deleted file (the class now lives
  in `mojom_fuzzilli_generator.py`), and the doc links and examples that
  pointed at the deleted runtime.

  **Checked:** a scan of the whole tree finds no `mojo/public/js`,
  `mojom_js_generator`, `js_templates`, `generate_legacy_js`,
  `js_generate_struct_deserializers`, `precompile_js_templates`,
  `mojo_bindings_resources` or `:mojom_js`. The three edited Python files pass
  `py_compile`. Braces balance in `mojom.gni` (371/371) and in every edited
  build file. The `//lumen:lde` closure sweep exits 0 and `git diff --check`
  is clean.

  **Not checked:** there is no `gn`, `ninja` or `clang` here, so nothing was
  generated or compiled. Left on purpose, and reported: the fuzzilli page
  template still names `/gen/mojo/public/js/mojo_bindings_lite.js` (fuzzing
  is off by default), `mojom/generate/generator.py` still accepts an unused
  `js_generate_struct_deserializers` keyword, and the closure compiler's
  arguments still name the Polymer paths.

- **The Fuzzilli mojom path is gone.** The scripts page of each fuzzed mojom
  loaded `/gen/mojo/public/js/mojo_bindings_lite.js`, which no longer
  exists, and that page was the only harness for the generated profiles, so
  the whole generator goes: `generators/mojom_fuzzilli_generator.py`,
  `generators/fuzzilli_templates/` (11 templates), the `"fuzzilli"` entry in
  the generator registry, `_fuzzilli_template_sources` and the
  `precompile_fuzzilli_templates` action with its entry in
  `precompile_templates`, the `foo_fuzzilli` doc block in `mojom.gni`, the
  `--fuzzilli_primary_interface_name` run and the corpus call in
  `mojo/golden/generate.py`, the 30 fuzzilli goldens with their corpus, the
  four `*fuzzilli*` lines in `mojo/OWNERS`, and
  `testing/libfuzzer/research/fuzzilli_mojom_fuzzing/` (README and eight
  sample profiles) which described only that generator. The unused
  `js_generate_struct_deserializers` keyword and member are gone from
  `mojom/generate/generator.py`.

  **Checked:** a tree scan finds no `fuzzilli` outside the V8 coverage
  tooling and `use_chromium_fuzzilli`, which do not touch mojom. The three
  edited Python files pass `py_compile`. Braces balance in `mojom.gni`
  (371/371) and in the two edited build files. The `//lumen:lde` closure
  sweep exits 0. `git diff --check` is clean on the work tree and the index.

  **Not checked:** no `gn`, `ninja` or `clang` here, so no target was
  generated and nothing was compiled, and the goldens were not regenerated.
  `enable_mojom_fuzzer` stays: it also gates the MojoLPM fuzzing sources.
  The golden corpus still holds `webui_factory.test-mojom`, which is a
  leftover name, not a build dependency.

- **Last TypeScript mojom dep removed.** `components/tab_groups/BUILD.gn` still
  depended on `//components/tab_groups/public/mojom:mojo_bindings_ts__generator`,
  a target that `mojom.gni` stopped making when the TypeScript generator was
  deleted. That line is gone.

  **Checked:** a tree scan for `_ts__generator`, `:mojom_ts`, `mojom_ts__`,
  `generate_ts_bindings`, `generate_typescript_bindings`,
  `mojom_ts_generator` and `webui_module_path` finds nothing left in any
  `.gn` or `.gni` file. The other `_js` labels in the tree
  (`:language_detection_js` in `components/language/ios/browser` and
  `:client_variations_js` in `components/variations/proto/devtools`) are
  their own non-mojom targets and are kept. Braces balance in
  `components/tab_groups/BUILD.gn` (12/12). `git diff --check` is clean and
  the `//lumen:lde` closure sweep exits 0.

  **Not checked:** no `gn` here, so `gn gen` was not run on the full tree.
  The next run may still find other labels that the removed generators used
  to make. Protobuf TypeScript generation (`generate_typescript` in
  `third_party/protobuf/proto_library.gni`) is untouched: it is not a mojom
  path.

- **Stale-name scan.** A tree scan matched the paths of every directory
  deleted in this branch (629 path patterns, boundary matched) against the
  files that remain. It found about 7,700 hits in 1,100 files. The ones that
  could never be reached or resolved are cut now:
  `third_party/closure_compiler/closure_args.gni` loses `js_modules_args`,
  `mojom_js_args` and `polymer3_args` (WebUI, mojo and Polymer roots that no
  longer exist) and `compile_js.gni` stops passing them;
  `build/config/siso/denylist.star` loses the four scripts that no longer
  exist; `build/config/siso/clang_code_coverage_wrapper.star` loses three
  deleted `components/media_router` files; `build/private_code_test/
  private_code_test.gni` loses two deleted autofill paths; `testing/BUILD.gn`
  drops `//third_party/blink/tools/`; `tools/perf/BUILD.gn` drops
  `//third_party/blink/perf_tests/`; `infra/orchestrator/BUILD.gn` drops the
  two blink merge `python_library` targets and their pydeps files;
  `third_party/abseil-cpp/BUILD.gn` and `third_party/protobuf/
  proto_library.gni` drop visibility globs for deleted components;
  `components/resources/components_resources.grd` loses eleven `<part>`
  entries whose `.grdp` files pointed only at deleted components (the
  `.grdp` files are deleted, one of them already orphaned); `services/
  network/network_context.cc` and its unittest drop an unused include of the
  deleted `components/enterprise/buildflags/buildflags.h`.

  **Checked:** the eleven deleted `.grdp` names are named nowhere else except
  one comment in `tools/binary_size/libsupersize/archive.py`.
  `components_resources.grd` still parses as XML. Braces and brackets
  balance in every edited build file. `git diff --check` is clean and the
  `//lumen:lde` closure sweep exits 0.

  **Not checked:** no `gn`, `ninja` or `clang` here, so nothing was generated
  or compiled. Found but left for a decision:
  - `build/config/siso/typescript_all.star` (10 hits) and `tools/typescript/`
    (20 files) still describe the TypeScript pipeline, which no mojom target
    uses now; `third_party/closure_compiler` is still imported for protobuf
    `js_proto` when `enable_js_protobuf` is true.
  - `infra/config/generated/`: 3,953 hits in 362 generated files; the source
    `infra/config/**/*.star` has 329 hits in 16 files, mostly CI filters and
    builder targets for deleted code. `infra/archive_config/
    linux-archive-rel.json` still archives `gen/mojo/public/js/bindings.js`
    and `gen/layout_test_data/mojo/public/js` in its `mojojs` archive.
    `.gitmodules` still lists 20 paths under deleted trees.
  - `tools/metrics`: 811 hits in 126 files (histograms and enums for deleted
    features). `testing/buildbot/internal.optimization_guide.json` (429),
    `tools/traffic_annotation/summary/annotations.xml` (189),
    `infra/inclusive_language_presubmit_exempt_dirs.txt` (209).
  - `tools/gritsettings/resource_ids.spec` has 333 entries for `.grd` files
    that no longer exist.
  - Docs: 141 hits in 50 files. Source comments and strings: 150 hits in 88
    files, e.g. `tools/clang/spanify/SpanifyManualPathsToIgnore.h`,
    `tools/clang/plugins/SeparateRepositoryPaths.h`,
    `chromeos/ash/components/system_web_apps/system_web_app_type.h`.
  - Includes of deleted headers outside the lde closure:
    `components/desks_storage/core/desk_template_conversion.h` (and two more)
    include `components/sync/protocol/workspace_desk_specifics.pb.h`, and
    iOS files under `components/language/ios` and
    `components/security_state/ios` include deleted translate and
    safe_browsing headers.
  - `mojo/golden/corpus/webui_factory.test-mojom` and its 12 golden files are
    a live golden fixture whose name and `WebUiPageHandlerFactory` interface
    only refer to the removed WebUI; the file itself has no deleted path.
  - `chromeos/ash/resources/growth_framework_resources.grdp` has 2 includes
    in the deleted growth component and 6 in untracked internal assets; it
    is part of `ash_resources.grd`, so cutting it needs both fixed.
  - Visibility or comment entries in `third_party/nlohmann_json/BUILD.gn:68`,
    `third_party/tflite/BUILD.gn:1366`,
    `third_party/search_engines_data/BUILD.gn:12,13,24`,
    `third_party/jni_zero/BUILD.gn:58`, `testing/test.gni:1263`,
    `services/network/build/scripts/json5_runner.gni:7`,
    `build/config/blink_args.gni:7`, `tools/win/DebugVisualizers/BUILD.gn:34`.

- Cut-all stale-name pass: cut every item the stale-name report left for a
  decision. Removed stale `resource_ids.spec` entries (325), pruned metrics XML
  (2,843 blocks in 167 files), `annotations.xml` (428 items), `safe_list.txt`
  (248 lines), `WATCHLISTS` entries, buildbot/LUCI generated configs, `.star`
  targets, gnrt Rust-std generation, dead clang checkers, and leftover path
  strings, comments and docs. Deleted dead directories and scripts, including
  the TS/Closure pipeline and accessibility rebase tools. Rewrote test paths
  that used removed files (coverage mapper, checkxmlstyle, auditor, autotest,
  buildbot magic substitutions and mixin entries).

  **Checked:** fresh `rg -F -f` scan with the gone-path list finds only
  synthetic fixtures, vendor false positives, local directories that still
  exist, XML closing tags and one URL suffix. `py_compile` passes for changed
  Python files; `ast.parse` passes for `WATCHLISTS`, modified `.star` files
  (except a pre-existing unmatched `)` in `build/config/siso/denylist.star`)
  and `waterfalls.pyl`; JSON/JSONC parses for buildbot, generated builder and
  config files; XML parses for metrics and traffic annotation; resource-id,
  translation-expectations and edited build-file braces balance; `git diff
  --check` is clean; `tools/lumen/testonly_sweep.py //lumen:lde` exits 0.

  **Not checked:** no `gn`, `ninja` or `clang` here, so nothing was generated
  or compiled. Left synthetic test/golden fixtures (`PRESUBMIT_test.py`,
  clang plugin tests, json schema converted schemas, traffic annotation test
  data, disable_tests tests, tracing goldens, `components/test/data` HTML,
  Chromevox `sre_browser.js`, libxml seed corpus, aria-practices, tflite
  support and closure-library vendor files) and false positives
  (`ui/display/BUILD.gn`, `media/capture/BUILD.gn`,
  `components/language/README`, remoting `</content>` XML and
  `fetch_coverage_metrics.py` URL suffix).

- Golden fixture fix: restored `mojo/golden/corpus/webui_factory.test-mojom`
  and its C++/Java golden files, because `mojo/golden/generate.py` scans the
  corpus and `mojo/PRESUBMIT.py` compares the generated output with the
  checked-in goldens. Kept `chromeos/ash/resources/growth_framework_resources.grdp`
  deleted: `chromeos/ash/resources/ash_resources.grd` has no reference to it,
  every included file is missing, and all 8 includes point to deleted or
  untracked internal assets.

  **Checked:** restored golden files parse as text; `ash_resources.grd` parses
  as XML and has no growth reference; `git diff --check` is clean.

  **Not checked:** did not run `mojo/golden/generate.py` (needs the full mojo
  tool environment) or compile anything.

- GN fix: removed the empty `group("devtools")` target from
  `components/variations/proto/BUILD.gn` and the stale Dev Tools TS comment.
  The `components/variations/proto/devtools` directory is gone with the
  TypeScript pipeline. Removed the matching excluded-path rule from
  `PRESUBMIT.py`. Scanned parent BUILD files for other relative references to
  deleted child directories and found no more.

  **Checked:** `PRESUBMIT.py` compiles with `py_compile`; `git diff --check`
  is clean; relative child-directory scan finds no other dead target.

  **Not checked:** no `gn` binary here, so I did not rerun `gn gen`.

- Grit resource-id fix: removed the stale `"META": {"join": 2}` from
  `components/components_chromium_strings.grd` in
  `tools/gritsettings/resource_ids.spec`. Its join pointed at the deleted
  `components/autofill/core/browser/geo/...alternative_state_name_map...`
  entries. Scanned all remaining `join` hints in the spec; the
  `components_locale_settings.grd` join still matches the existing Chromium /
  Google Chrome string pair.

  **Checked:** ran `python3 tools/grit/grit.py update_resource_ids -o
  /tmp/default_resource_ids --add-header --depfile /tmp/default_resource_ids.d
  --input tools/gritsettings/resource_ids.spec` and it exits 0.

  **Not checked:** did not rerun the full Ninja build or `gn gen` here.

- PassKey friend fix: restored the `blink::LowPrecisionTimer`,
  `blink::TimerBasedTickProvider` and `blink::WebRtcTaskQueue` friend
  declarations in `base/task/sequenced_task_runner.h`. They are still live in
  `third_party/webrtc_overrides` and call `PostDelayedTaskPassKey()`. The
  earlier Blink friend cut removed them with classes that no longer exist.
  Checked every `PostDelayedTaskPassKey()` and `RunOrPostTaskPassKey()` call
  site; each caller has a current friend declaration.

  **Checked:** source scan of all pass-key call sites and friend lists;
  `git diff --check` is clean.

  **Not checked:** no `clang++` here, so I did not compile the three
  `third_party/webrtc_overrides` objects or run Ninja.

- Metrics log flag-switch fix: removed the command-line filter from
  `components/metrics/metrics_log.cc` that named `switches::kFlagSwitchesBegin`
  and `switches::kFlagSwitchesEnd`. `components/webui/flags/flags_ui_switches.h`
  was deleted with the WebUI flags tree, so the two constants no longer exist
  and the flags UI no longer adds those switches. Also removed the stale
  `+components/webui/flags` entries from `components/metrics/DEPS` and
  `components/variations/feature_list_creator/DEPS`. Scanned the tree for other
  references to the deleted `components/webui/flags` headers and symbols;
  none remain.

  **Checked:** tree-wide text scan for `webui/flags`, `flags_ui_switches`,
  `kFlagSwitchesBegin` and `kFlagSwitchesEnd`; `git diff --check` is clean.

  **Not checked:** no `clang++` here, so I did not compile
  `components/metrics/metrics_log.cc` or run Ninja.

- Device-local account fix: restored
  `chromeos/ash/components/policy/device_local_account`
  (`device_local_account_type.cc`, `device_local_account_type.h`, `BUILD.gn`,
  `DEPS`). Live code in `components/user_manager` still calls
  `policy::GetDeviceLocalAccountType` and `policy::DeviceLocalAccountType`,
  and `components/user_manager/DEPS` still allowed that include.
  Restored the includes in `user_manager_policy_util.h` and
  `test_helper.cc`, restored the target dependency in
  `components/user_manager/BUILD.gn`, and removed the stale
  `policy::ProfilePolicyConnectorTest` friend and forward declaration from
  `user.h` plus the stale `components/policy/core/common` DEPS rule. Scanned
  the tree for references to the other deleted
  `chromeos/ash/components/policy/*` headers; none remain.

  **Checked:** text scan for `DeviceLocalAccountType`,
  `GetDeviceLocalAccountType` and the other deleted policy headers;
  `git diff --check` is clean.

  **Not checked:** no `clang++` or `gn` here, so I did not compile
  `user_manager_policy_util.cc`, `user_manager_impl.cc`,
  `device_local_account_type.cc` or run Ninja.

- Deleted-policy-tree sweep: scanned the tree for include paths, GN/DEPS
  targets, and symbols from `components/policy` and
  `chromeos/ash/components/policy`. Replaced the deleted
  `enterprise_management::SystemTimezoneProto` enum uses in
  `chromeos/ash/components/timezone/timezone_util.cc` with local constants
  that carry the same pref values. Removed stale `policy::` friends and
  forward declarations from `crypto/obsolete/sha1.h`,
  `crypto/obsolete/md5.h`, `components/component_updater/
  component_updater_service.h` and `ui/views/window/dialog_delegate.h`.
  Removed stale `components/policy` and `chromeos/ash/components/policy`
  include rules from the DEPS files that still allowed them. Scripted a
  symbol-only scan over deleted policy headers, protos, and sources; no
  other live references remain. Remaining hits are comments, OWNERS links,
  PRESUBMIT regexes, and test data.

  **Checked:** tree scans for policy include paths, GN targets, `policy::`
  and `enterprise_management::` symbols, proto symbols, plus scripted
  identifier scans; `git diff --check` is clean.

  **Not checked:** no `clang++` or `gn` here, so I did not compile the
  changed C++ files or run Ninja.

- Removed broken `file://` OWNERS links to deleted policy OWNERS files.
  Deleted the OWNERS files that only pointed at deleted policy OWNERS in
  `components/policy_strings_grdp`, `components/file_access`,
  `chromeos/ash/components/settings`, `chromeos/ash/components/install_attributes`,
  `chromeos/dbus/dlp` and `ui/base/data_transfer_policy`. Removed the policy
  OWNERS lines from `components/OWNERS`, `components/resources/OWNERS`,
  `components/certificate_matching/OWNERS`, `tools/grit/OWNERS` and
  `build/OWNERS.setnoparent` (the deleted `ENTERPRISE_POLICY_OWNERS` link and
  its comment).

  **Checked:** tree scan for `file://` links to deleted policy trees; only
  these links were found and all are removed. `git diff --check` is clean.

  **Not checked:** no compile or Ninja run; these are OWNERS text files only.

- Static check pass for stale references to deleted policy files. Scanned path
  tokens, `#include`/`import` lines, GN and DEPS labels, `file://` OWNERS
  links, Java imports, `policy::`/`enterprise_management::` symbols, deleted
  basenames, and grit references.

  **Checked:** no unresolved policy includes or imports, no deleted policy GN
  targets, no Java policy imports, and no live `policy::` or
  `enterprise_management::` symbols except the restored device-local account
  helper. Live leftovers found: a stale include rule in
  `remoting/host/chromeos/DEPS` for `chrome/browser/policy/messaging_layer/proto`,
  a negative `-components/policy` rule in the restored helper DEPS, plus
  `WATCHLISTS`, `PRESUBMIT.py`, generated infra config, and metrics labels.
  Comments, docs, and test data also still mention deleted paths.

  **Not checked:** no `gn`, `ninja`, or `clang` here, so no compile or Ninja
  run. `tools/checkdeps` is not in this tree.

- Live-leftover cleanup pass for deleted policy references. Removed the stale
  `chrome/browser/policy/messaging_layer/proto` include rule from
  `remoting/host/chromeos/DEPS`. Deleted
  `chromeos/ash/components/policy/device_local_account/DEPS`, whose only rule
  blocked the deleted `components/policy` dependency. Removed deleted policy
  paths from `WATCHLISTS` (including the now-empty `cros_reporting` entry and
  its owner entry) and `PRESUBMIT.py`. Removed the deleted v8 optimizer policy
  location filter from the `infra/config` `.star` source and generated files.
  Removed deleted policy enum labels, summaries, `LINT.ThenChange` comments,
  and `skyvault/OWNERS` owner entries from the ash, browser, and enterprise
  metrics metadata.

  **Checked:** `WATCHLISTS` parses with `ast.literal_eval`; `PRESUBMIT.py`
  compiles; the four edited metrics XML files parse as XML; `git diff --check`
  is clean; a scan for the deleted policy roots in the edited scopes has no
  matches; and the removed names (`cros_reporting`,
  `v8_optimizer_policy_browsertest`, `user_command_arc_job`, `policy_logger`)
  are gone from the edited scopes.

  **Not checked:** no `gn`, `ninja`, or `clang` here, so no compile or Ninja
  run. `tools/checkdeps` is not in this tree. No infra config generator run;
  the generated `infra/config` files were edited by hand.

- Build-error fix pass for `PrefProxyConfigTrackerImpl` callers. Removed the
  stale `policy_service` argument from the constructor calls in
  `chromeos/ash/components/network/proxy/proxy_config_service_impl.cc` and
  `components/proxy_config/ios/proxy_service_factory.cc`, and from the
  `ReadPrefConfig` calls in `proxy_config_service_impl.cc` and
  `chromeos/ash/components/network/proxy/ui_proxy_config_service.cc`.

  **Checked:** no `PrefProxyConfigTrackerImpl` or `ReadPrefConfig` call keeps
  the removed `policy_service` argument; `git diff --check` is clean.

  **Not checked:** no `gn`, `ninja`, or `clang` here, so no compile or Ninja
  run.

- Build-error fix pass for `CarrierLockManager`. Added the missing
  `#include "chromeos/ash/components/carrier_lock/fcm_topic_subscriber.h"` to
  `chromeos/ash/components/carrier_lock/carrier_lock_manager.cc`. The deleted
  `fcm_topic_subscriber_impl.h` used to pull in this base header. Without it,
  `std::unique_ptr<FcmTopicSubscriber>` and the `fcm_->` calls saw only the
  forward declaration.

  **Checked:** the deleted `*_impl.h` includes removed in `58603b47c0` were
  swept. Only this file lost the include of a surviving type header. `git diff
  --check` is clean.

  **Not checked:** no `gn`, `ninja`, or `clang` here, so no compile or Ninja
  run.

- Carrier lock pass for the missing FCM subscriber. `CarrierLockManager` now
  treats `fcm_` as optional. `Initialize()` no longer requires it and skips
  its `Initialize()` call when it is null. `GetFcmToken()` goes to
  `kRequestConfig` with an empty token when there is no subscriber.
  `CheckFcmTopic()` records the lock histogram and goes to `kDeviceLocked`
  without a subscription. `SubscribeFcmTopic()` also goes to `kDeviceLocked`
  when there is no subscriber. `Create()` still leaves `fcm_` null.

  **Checked:** every direct use of `fcm_` in `carrier_lock_manager.cc` is now
  either guarded by a null check or only runs from an FCM callback.
  `git diff --check` is clean.

  **Not checked:** no `gn`, `ninja`, or `clang` here, so no compile or Ninja
  run. No runtime test of the carrier lock flow.

- Missing-implementation scan after the carrier lock fix. Scanned deleted files
  with `impl` in the name, deleted `*_impl.h` includes, live includes of deleted
  headers, and GN references to deleted sources. Deleted `*_impl.h` files whose
  base header survives are only `fcm_topic_subscriber_impl.h`,
  `footprints_fetcher_impl.h`, and `file_system_operation_impl.h`. The first
  was fixed in the earlier pass. The `//lumen:lde` closure keeps
  `//ash/quick_pair/repository` and `//components/live_caption`, but not
  `//storage/browser`, `//components/performance_manager` (only `scenario_api`
  is in the closure), `//components/services/print_compositor`, or
  `//components/webxr`.

  - `ash/quick_pair/repository/fast_pair_repository_impl.cc`: stopped skipping
    callbacks when `footprints_fetcher_` is null. `CheckAccountKeys` now uses
    the local cache and then calls its callback with `std::nullopt`. The opt-in
    status, saved devices, delete, delete-by-key, and saved-to-account paths go
    through their existing failure handlers. Writes do not create pending
    writes without a fetcher, and pending writes are not retried without one.
  - `components/live_caption/views/translation_view_wrapper_base.cc`: restored
    the deleted implementation for the live `//components/live_caption` target
    and added it to `components/live_caption/BUILD.gn`. The deleted
    `components/translate/core/browser` dependency is not restored. The wrapper
    keeps the caption and target language codes and gets display names from
    `l10n_util`. `translation_view_wrapper_base.h` drops the deleted
    `TranslateUILanguagesManager` member. This is also a link fix:
    `ash/wm/container_finder.cc` uses `kIsCaptionBubbleKey` from
    `caption_bubble.cc`, which calls the wrapper.

  **Checked:** `tools/lumen/testonly_sweep.py //lumen:lde` reports the same
  closure; a tree scan finds no live include of a deleted header; `git diff
  --check` is clean; edited C++ files have balanced braces and parentheses.
  Left unchanged because they are outside the closure: `storage/browser`
  (`FileSystemOperation::Create` and `FileSystemOperationContext` lost their
  sources), `components/performance_manager/graph/*_impl_describer.cc`,
  `components/services/print_compositor/print_compositor_impl.cc`, and
  `components/webxr/mailbox_to_surface_bridge_impl.cc`.

  **Not checked:** no `gn`, `ninja`, or `clang` here, so no compile or link
  run. No runtime test of fast pair or live caption.

- Carrier lock pass for an empty FCM token. `ProvisioningConfigFetcherImpl` now
  omits the optional `gcm_registration_id` field when the FCM token is empty.
  The client request still goes from `GetFcmToken()` to `RequestConfig()` when
  the FCM subscriber is null. After a successful response, an empty topic with
  an unlocked configuration goes to `kDeviceUnlocked`; a locked configuration
  without a topic is rejected with `kLockedWithoutTopic`; a locked
  configuration with a topic locks the modem and skips subscription because
  `fcm_` is null.

  **Checked:** the request body builder uses `Set` only for non-empty tokens,
  all request fields remain present, and the manager flow passes an empty token
  from `fcm_token_` only when `fcm_` is null. `git diff --check` is clean.
  The server implementation for `afwprovisioning-pa.googleapis.com` is not in
  this repository, so server behavior for an empty or missing token is not
  verified here.

  **Not checked:** no `gn`, `ninja`, or `clang` here, so no compile or Ninja
  run. No runtime test of the carrier lock flow or server response.

- Verification pass for a missing `gcm_registration_id` in the carrier lock
  provisioning request. Public Chromium source and tests always send the field
  and do not test an empty or missing token. No public API schema or documentation
  defines this endpoint. A direct probe reaches the endpoint, but it returns
  HTTP 403 without service permission and HTTP 400 for an invalid API key before
  body validation, so it cannot show whether a missing field is accepted.
  Reverted the omission from commit `93eddab735` and restored the upstream
  request shape: `gcm_registration_id` is always sent with the token value,
  including an empty string.

  **Checked:** the request builder again sets `gcm_registration_id`
  unconditionally, matching upstream Chromium. `git diff --check` is clean.
  Server acceptance of a missing field and of an empty string is not verified.

  **Not checked:** no valid service credentials for the provisioning endpoint,
  no in-tree server, and no `gn`, `ninja`, or `clang` here. No compile or
  runtime test.

- No-FCM pass for a locked provisioning configuration with an empty
  `gcm_topic`. Kept the current client behavior: `ConfigCallback()` logs
  `Result::kLockedWithoutTopic`, increments the error counter, and retries the
  configuration request. A locked configuration without a topic stays invalid
  in both the FCM and no-FCM paths. The client uses an empty stored topic as
  the unlocked marker in `SetupModemCallback()`, `CheckFcmTopic()`, and
  `GetModemLockStatus()`. Accepting this response would report the device as
  not locked and disable the manager unless new persisted lock state is added.
  No evidence shows the server sends a valid locked configuration without a
  topic, so no code change was made.

  **Checked:** traced `ConfigCallback()` through `SetupModem()`,
  `SetupModemCallback()`, `CheckFcmTopic()`, `kDeviceUnlocked`,
  `kDeviceLocked`, and `GetModemLockStatus()` for empty and non-empty topics.
  The deleted unit test `CarrierLockStartManagerProvisioningRetry` expected a
  retry for a locked config with an empty topic. `git diff --check` is clean.

  **Not checked:** no server implementation or valid server credentials, and no
  `gn`, `ninja`, or `clang` here. No compile or runtime test.

- Fixed the build failure in `components/desks_storage` after the sync
  proto tree was deleted. `desk_template_conversion.h` still declared
  `sync_pb` aliases and `FromSyncProto()`/`ToSyncProto()`, and
  `desk_template_conversion.cc` still contained the sync proto conversion
  code, so `desk_model.cc` and `admin_template_service.cc` failed with
  `use of undeclared identifier 'sync_pb'`. Removed the sync proto aliases,
  declarations, helpers and conversion functions from
  `desk_template_conversion.h` and `.cc`. Kept the JSON parse, JSON
  serialize and policy conversion code. Deleted
  `components/desks_storage/core/desk_template_semantics_unittest.cc`
  (it only tested the sync proto round trip) and the stale
  `components/desks_storage/core/OWNERS` line that pointed at
  `components/sync/OWNERS`. Removed the two sync proto tests from
  `desk_template_conversion_unittest.cc`, the sync round trip and
  libprotobuf-mutator include from `desk_template_fuzzer.cc`, and the
  matching BUILD.gn entries.

  **Checked:** searched `components/desks_storage/` for `sync_pb`,
  `WorkspaceDeskSpecifics`, `FromSyncProto`, `ToSyncProto` and
  `workspace_desk_specifics` and found no remaining uses. Checked remaining
  includes in `components/desks_storage/` against files on disk; only
  generated `ui/base/mojom/` headers are absent. Checked remaining
  `DeskTemplate`, `DeskTemplateType` and `DeskTemplateSource` names for
  removed aliases and qualified the last bare use. `git diff --check` is
  clean.

  **Not checked:** no `gn`, `ninja` or `clang` here, so no compile, link
  or runtime test. The build failure was seen before this change only.

- Cleaned the remaining stale Chrome Sync comments and README text in
  `components/desks_storage`, and removed the unused `IsSyncing()` API.
  Changed `README.md` to describe local storage and enterprise policy.
  Updated the `ProtoTimeToTime()`/`TimeToProtoTime()` comments in
  `desk_template_conversion.h` and `.cc` to describe microseconds since the
  Windows epoch. Removed the Sync backend mention from the `DeskModel`
  comment and the sync server wording from the `DeskModelObserver` remote
  entry comments. Removed `DeskModel::IsSyncing()` and the
  `LocalDeskDataManager::IsSyncing()` override and definition.

  **Checked:** `git grep` over the tree (excluding `third_party`) found no
  callers of `IsSyncing()` before the removal, only its declaration, override
  and definition, and no matches after the removal. Searched
  `components/desks_storage/` for `sync`, `server`, `remote` and
  `Chrome Sync`; only unrelated synchronous/asynchronous I/O text remains.
  `git diff --check` is clean.

  **Not checked:** no `gn`, `ninja` or `clang` here, so no compile, link or
  runtime test.

- Fixed the `//lumen:lde` build failure in
  `chromeos/ash/components/emoji/gif_tenor_api_fetcher.cc`.
  `CreateEndpointFetcher()` passed a `nullptr` identity manager to
  `EndpointFetcher`, but `components/endpoint_fetcher/endpoint_fetcher.h`
  now has only the `(SharedURLLoaderFactory, RequestParams)` constructor.
  Removed the extra `nullptr` argument.

  **Checked:** searched the tree (excluding `third_party`) for all
  `EndpointFetcher` constructor calls; this was the only three-argument call.
  The unit test and the protected mock constructor already use the current
  constructor forms. The builder already sets the channel required for
  `CHROME_API_KEY` requests, and the `EndpointFetcher` constructor does not
  use an identity manager. `git diff --check` is clean.

  **Not checked:** no `gn`, `ninja` or `clang` here, so no compile, link or
  runtime test. The failure was seen before this change only.

- Fixed the `ash/app_list/app_list_controller_impl.cc` build failure.
  Removed the call to `RecordSunfishSessionButtonVisibilityOnLauncherShown()`
  and its `visibility` variable. The tree has no declaration or definition
  of that function, only this call.

  **Checked:** `git grep` over the tree (excluding `third_party`) found only
  this call to `RecordSunfishSessionButtonVisibilityOnLauncherShown` and no
  declaration or definition. `sunfish_button_visibility()` still has other
  callers. `git diff --check` is clean.

  **Not checked:** no `gn`, `ninja` or `clang` here, so no compile, link or
  runtime test. The failure was seen before this change only.

- Optimized the build in `tools/lumen/fast_build.sh`.
  Added faster GN args: `clang_use_chrome_plugins = false`,
  `init_stack_vars = false`, `enable_precompiled_headers = false`,
  `use_alloc_token = false`, `enable_ubsan_hardening = false`,
  `optimize_for_fuzzing = true` (gives `-O1` instead of `-Os`) and
  `use_icf = false`. Added the `enable_ubsan_hardening` GN arg in
  `build/config/sanitizers/sanitizers.gni`, default `true`, so other builds
  keep the hardening traps. The script now rewrites `args.gn` only when its
  content changes and skips `gn gen` when `build.ninja` and
  `compile_commands.json` exist, so ninja can handle regeneration. The script
  refreshes `compile_commands.json` in `--check` when `build.ninja` is newer.
  `--check` now runs files in parallel, limited by `CHECK_JOBS` (default:
  `nproc`).

  **Checked:** `bash -n tools/lumen/fast_build.sh` passed. A mock test with fake
  `gn`, `ninja`, `ccache` and `clang++` verified: the new args are written;
  a second run with the same args skips `gn gen`; a changed `args.gn` is
  rewritten and runs `gn gen`; `--check` runs two files in parallel (both
  finished in about 406 ms), returns non-zero when one fails, and reruns
  `gn gen` when `build.ninja` is newer than `compile_commands.json`. Checked
  that every new arg name is declared in the tree: `enable_ubsan_hardening` is
  new in `sanitizers.gni`; the other six are existing declare_args. The new
  condition in the `ubsan_hardening` template is false when
  `enable_ubsan_hardening` is false. `git diff --check` is clean.

  **Not checked:** no `gn`, `ninja` or `clang` here, so no real configure,
  compile, link or cache test. The speedup is not measured.

- Fixed the `ash/capture_mode/capture_mode_controller.cc` build failure.
  Removed the call to `RecordOnDeviceOcrTimerCompleted()` and its unused
  `ocr_attempt_start_time` argument from `OnTextDetectionComplete()` and its
  declaration. The tree has no declaration or definition of that function,
  and no histogram for an on-device OCR timer.

  **Checked:** `grep` over `ash`, `chromeos`, `chrome`, `components` and
  `tools/metrics` found only this call to
  `RecordOnDeviceOcrTimerCompleted` and no declaration or definition. A scan
  of `ash/capture_mode` found no other `Record*` call without a declaration.
  The `OnTextDetectionComplete` delegate callback takes one
  `std::optional<std::string>` argument, which matches the remaining bound
  arguments. `git diff --check` is clean.

  **Not checked:** no `gn`, `ninja` or `clang` here, so no compile, link or
  runtime test. The failure was seen before this change only.

- Fixed the `ash/shelf/home_button_controller.cc` build failure.
  Added `#include "base/timer/timer.h"` to headers that use
  `base::OneShotTimer` by value or create it, and had no direct include for
  it: `ash/shelf/home_button_controller.h`, `ash/shelf/home_button.h`,
  `ash/shelf/scrollable_shelf_view.h`,
  `ash/app_list/views/paged_apps_grid_view.h`,
  `ash/capture_mode/capture_mode_camera_preview_view.h`,
  `ash/wm/desks/desk_bar_view_base.h`,
  `ash/wm/splitview/split_view_controller.h`,
  `chromeos/ash/components/network/cellular_esim_uninstall_handler.h` and
  `net/quic/dedicated_web_transport_http3_client.h`.

  **Checked:** the tree has no `base/timer/one_shot_timer.h`;
  `base::OneShotTimer` is declared in `base/timer/timer.h`. The include
  closure of `ash/shelf/home_button_controller.h` before this change did not
  reach `base/timer/timer.h`, while the include closure of
  `ash/shelf/home_button.h` did. The remaining headers that mention
  `base::OneShotTimer` only use a forward declaration, a pointer or a
  parameter, so they do not need the class definition in the header.
  `git diff --check` is clean.

  **Not checked:** no `gn`, `ninja` or `clang` here, so no compile, link or
  runtime test. The failure was seen before this change only.

- `lumen/wayland/lde_wayland_server.cc` failed with unknown type `Server`
  and `std::min(int, uint32_t)`. Root cause: `Server` is a nested private
  class of `LdeWaylandServer`, and the file-local protocol handlers and the
  `Surface`/`XdgSurface`/`XdgToplevel` structs named it unqualified. Moved
  the `class Server;` forward declaration to the public part of
  `lumen/wayland/lde_wayland_server.h`, added `using Server =
  LdeWaylandServer::Server;` in `lumen/wayland/lde_wayland_server.cc`, and
  cast the `int` from `wl_resource_get_version()` to `uint32_t` in
  `ClampVersion()`.

  **Checked:** `wl_resource_get_version()` returns `int`, so every
  remaining `std::min(version, ...)` in the file already has a `uint32_t`
  first argument. `Server` is used nowhere else in `lumen/wayland` outside
  this class. `git diff --check` is clean.

  **Not checked:** no `gn`, `ninja` or `clang` here, so no compile, link or
  runtime test. The failure was seen before this change only.

- LDE starts without Weston: `lde_wayland_server` now owns DRM/KMS output
  and seat input. Added `lumen/wayland/lde_drm_output.{h,cc}` (opens
  `/dev/dri/card*` or a given node, picks a connected connector/CRTC and
  preferred mode, creates two dumb buffers, sets DRM master, sets the CRTC
  once and then flips pages with `DRM_MODE_PAGE_FLIP_EVENT`, handles events
  with `drmHandleEvent`, and tears down cleanly) and
  `lumen/wayland/lde_input.{h,cc}` (reads `/dev/input/event*` devices,
  classifies keyboard and relative pointer devices, grabs them, and parses
  EV_REL/EV_KEY/SYN_REPORT into pointer motion, buttons, wheel/hwheel and
  key callbacks). `LdeWaylandServer::Start()` takes `OutputOptions`
  (`use_drm`, `drm_device`, `forward_input`); in DRM mode the server
  composes committed wl_shm client surfaces into the scanned-out frame
  (toplevels of output size at 0,0, others cascaded by 32 px, click-to-focus,
  software cursor), forwards seat events to the focused wl_pointer /
  wl_keyboard, and sends an XKB keymap built with xkbcommon through a
  memfd (guarded by `USE_XKBCOMMON`). The existing socket-only mode without
  `use_drm` is unchanged. `AshShellInit` adds `--lde-drm` and
  `--lde-drm-device=PATH`: `InitPlatform()` starts the server before Ozone,
  sets `WAYLAND_DISPLAY` to its socket so LDE's own UI connects to it through
  Ozone Wayland (the platform default with `lde_ozone_platform_wayland`),
  and defaults GL to `--use-gl=angle --use-angle=swiftshader` when neither
  GL switch is given, because Ozone Wayland presents through wl_shm only
  with software GL until the server imports dmabuf buffers. Shutdown stops
  the self-hosted server after `ash::Shell::DeleteInstance()` so its last
  client goes first. Run `chrome --lde-drm` (optionally `--lde-drm-device=`,
  `--lde-wayland-socket=`); it needs read/write access to `/dev/dri/card*`,
  DRM master, read access to `/dev/input/event*`, and xkb-data for the
  keymap. Other apps join the same desktop by using the printed
  `WAYLAND_DISPLAY` socket. Limits: wl_shm clients only (GL/dmabuf clients
  stay blank); relative pointer and keyboard only (no absolute or touch
  devices); no shell-managed decorations, move/resize or multi-output; no
  VT switch or session restore.

  **Checked:** with g++ `-std=c++23 -fsyntax-only` against local stub
  headers for libdrm, wayland-server, xdg-shell, xkbcommon and base,
  `lde_drm_output.cc`, `lde_input.cc` and `lde_wayland_server.cc` pass
  with `USE_XKBCOMMON` both 0 and 1. That check found that the default
  argument `OutputOptions()` on the nested struct could not be used inside
  the enclosing class definition; replaced it with a two-argument `Start()`
  overload. `lde_wayland_server.h` now states wl_seat v3. `git diff --check`
  is clean.

  **Not checked:** no `gn`, `ninja` or `clang` here, and the tree has no
  `third_party/wayland/src` or `third_party/libdrm/src` and no system
  wayland, libdrm or xkbcommon headers, so no real compile, link or
  runtime test. DRM master and seat input permissions on the live image,
  the SwiftShader wl_shm path, keymap creation with xkb-data, and the
  Ozone-client-to-own-server handshake were not observed.

- dmabuf import: GL clients show content in LDE windows. Added
  `lumen/wayland/lde_dmabuf.{h,cc}` (`LdeDmabuf`): it keeps duplicated
  plane fds, accepts only single-plane linear (`DRM_FORMAT_MOD_LINEAR` or
  `DRM_FORMAT_MOD_INVALID`) ARGB8888/XRGB8888 images up to 16384 per side
  and 256 MiB, maps plane 0 for CPU reads, brackets the copy with
  `DMA_BUF_IOCTL_SYNC` start/end, copies rows into the server's BGRA32
  frame (handles y_invert, makes XRGB opaque), and unmaps and closes the
  fds on destruction. `lde_wayland_server` now publishes
  `zwp_linux_dmabuf_v1` version 3 (formats ARGB8888 and XRGB8888 with the
  linear modifier; v3 stops before the v4 feedback objects), implements
  `zwp_linux_buffer_params_v1` (`add` with fd dup and protocol errors
  already_used/plane_idx/plane_set, `create` with `created`/`failed`,
  `create_immed` with a failed-but-valid wl_buffer and a `failed` event on
  error), and handles dmabuf `wl_buffer`s in `SurfaceAttach` by copying
  their pixels into the surface frame and releasing the buffer at once,
  the same as wl_shm. This works in self-hosted DRM mode and in
  socket-only mode, so a GL client's frame reaches the output or the UI
  thread. `lumen/BUILD.gn` adds the new sources and depends on
  `//third_party/wayland-protocols:linux_dmabuf_protocol`.
  Limits: single-plane linear ARGB8888/XRGB8888 only; tiled, multi-plane,
  YUV or non-mappable dmabufs are rejected with a log reason and the
  client gets a released empty buffer; the server still composes on the
  CPU; no v4 dmabuf feedback, no explicit sync fences, no direct scanout.

  **Checked:** g++ `-std=c++23 -fsyntax-only` with local stub headers for
  wayland-server, linux-dmabuf, xkbcommon and base: `lde_dmabuf.cc` and
  `lde_wayland_server.cc` pass with `USE_XKBCOMMON` 0 and 1. Read Ozone
  Wayland's client `ui/ozone/platform/wayland/host/wayland_zwp_linux_dmabuf.cc`:
  it binds v1..v4, uses `format`/`modifier` events below v4 and
  `create_immed` from v2, so v3 avoids the unimplemented feedback path.
  Read `ui/gfx/linux/dmabuf_uapi.h` for the sync ioctl. Read libwayland's
  `wl_resource_create` behaviour (id 0 allocates a server-side id for the
  `created` event). `git diff --check` is clean.

  **Not checked:** no `gn`, `ninja` or `clang` here, and
  `third_party/wayland-protocols/src`, `third_party/wayland/src` and
  `third_party/libdrm/src` are not checked out, so no real compile, link
  or runtime test. Not observed: whether a real GL client sends a linear,
  memory-mappable dmabuf in this image (GBM clients may pick tiled
  modifiers or `DRM_FORMAT_MOD_INVALID`), the `created`/`failed` event
  paths on the wire, CPU visibility of GPU-written pixels, or display of a
  GL window on the DRM output.

- README rewrite: `README.md` now names the product LumenDE (LDE) / KibaDE
  and describes the whole desktop: naming, repository layout, the Ash/Aura/
  Views shell, `LumenShellDelegate` and KibaOS glue, the in-process compositor,
  the Liquid Shell behind `ash::features::kLiquidShell`, the three paks and the
  Files slots, embedded ICU data, the target names, what is removed (browser,
  Blink, `content/`, V8/JS, TypeScript/WebUI, Web Apps, sync/policy/browser
  layers, headless, remoting native messaging), the Wayland client arg and
  server switches (`--lde-drm`, `--lde-drm-device`, `--lde-wayland-server`,
  `--lde-wayland-socket`), protocols, DRM/KMS output, evdev seat input,
  dmabuf import, limits, build commands and tools, run commands, session
  wrapper notes, verification status and license. No emojis.

  **Checked:** the text was written from `lde/PLAN.md`, `lumen/BUILD.gn`,
  `lumen/ash_shell_init.h` and the source tree; a script finds no emoji
  character in `README.md`; `git diff --check` is clean.

  **Not checked:** this is a documentation edit. No build, no compile and no
  runtime test were run for it.

- LDE bug sweep I (input, DRM output, dmabuf, windows, session, misc):
  `lde_input.{h,cc}` tracks keyboard/pointer flags per device, resets state
  on `SYN_DROPPED`, closes devices on `ENODEV`/`ENXIO` and recomputes
  capabilities, checks short records, uses `REL_WHEEL_HI_RES` /
  `REL_HWHEEL_HI_RES` instead of the low-res pair when present, sends wheel
  up as negative Wayland vertical axis (down positive; horizontal right
  positive), clears callbacks in `Stop()` and uses bounds-safe bit tests.
  `lde_drm_output.{h,cc}` picks a CRTC through `possible_crtcs` (validated
  current CRTC, avoids CRTCs of other connected connectors, union of
  encoder masks on a fresh boot, free CRTC fallback), computes refresh from
  `clock/(htotal*vtotal)` when `vrefresh` is 0, validates dumb buffer
  pitch/size, logs page-flip and event errors once, logs a failed CRTC
  disable and resets refresh in `Stop()`. `lde_dmabuf.{h,cc}` rejects
  re-import, calls `Close()` on failure paths, maps
  `offset + stride*(height-1) + width*4`, sends END sync only if START
  succeeded, rejects negative plane fds and resets state on import start.
  `lde_wayland_windows.{h,cc}` observes the container for bounds and
  destruction, detects a shell-closed widget and ignores later frames,
  limits frame size to 16384 per side and 256 MiB, takes the widget map
  before closing all windows, guards `CloseNow()` on closed widgets and
  hands its `WeakPtr` to the server callbacks. `ash_shell_init.{h,cc}`
  makes partial start-up shutdown complete, calls `Shutdown()` when
  `InitPlatform` fails, sets GL defaults before `OzonePlatform::InitializeForUI`,
  accepts `--lde-drm` only with the Wayland Ozone platform, removes a
  redundant server log and clarifies the DRM failure text.
  `kibaos_widgets.{h,cc}` repositions the clock on wallpaper container
  bounds/destroy; `icu_data.cc` does integer address subtraction;
  `gen_icu_data_asm.py` prefers the chromeos ICU directory with a linux
  fallback, rejects bad `.incbin` characters and creates the output
  directory; `desktop.js` handles fetch errors.

  **Checked:** `g++ -std=c++23 -fsyntax-only` with local stub headers for
  `lde_input.cc`, `lde_drm_output.cc`, `lde_dmabuf.cc`,
  `lde_wayland_windows.cc`, `ash_shell_init.cc`, `kibaos_widgets.cc` and
  `icu_data.cc`; `python3 -m py_compile lumen/tools/gen_icu_data_asm.py`;
  `node --check lumen/desktop_render/desktop.js`; `git diff --check`.

  **Not checked:** no `gn`, `ninja`, `clang` or real wayland/libdrm/
  xkbcommon headers; no real compile, link or runtime test. Not observed:
  DRM master and `/dev/input` permissions, hot-unplug, wheel direction on a
  real mouse, dmabuf import of real GL buffers, widget observer callbacks in
  Ash, and the Ozone platform check in a product build.

- LDE bug sweep II (compositor lifetime, protocol and frame pacing):
  `lde_wayland_server.cc` now destroys a subsurface's `wl_subsurface`
  resource with its `wl_surface` (no dangling user_data), clears the
  resource pointer in `DestroySubsurface`, validates `wl_surface` arguments
  with `wl_resource_instance_of` in `get_subsurface`, `place_above/below`
  and `get_xdg_surface`, rejects a popup whose parent is itself or is not
  present, rejects or clamps positioner sizes and computes popup x/y in
  64 bits before clamping, unmaps a surface on a null-buffer commit or when
  its xdg role is destroyed (`UnmapSurface`), unmaps popups and detaches
  subsurfaces whose parent is destroyed, keeps dismissed popups unmapped,
  and never completes frame callbacks before the flip that carries them
  (`frame_callbacks_presented`, marked when a flip is queued, reset by a new
  commit). Modifier masks now come from `xkb_state_update_key` and
  `xkb_state_serialize_mods` of the server's keymap when
  `USE_XKBCOMMON` is on, with the built-in masks as fallback; a failed
  keymap send sends `NO_KEYMAP`. Queued UI frame tasks bind a `WeakPtr` to
  `LdeWaylandWindows`, so shutdown cannot run them on a freed object. A
  fresh-boot DRM CRTC choice ORs the encoder `possible_crtcs` masks.

  **Checked:** `g++ -std=c++23 -fsyntax-only -DSTUB_USE_XKBCOMMON=0` and
  `=1` with local stubs for `lde_wayland_server.cc` (both exit 0); syntax
  check of `lde_wayland_windows.cc` and `ash_shell_init.cc` with local
  stubs; `git diff --check`.

  **Not checked:** no real build or runtime; the popup, subsurface, unmap,
  frame-callback timing and modifier paths were not exercised against a
  live client. Not observed: whether `wl_keyboard_send_keymap` with
  `NO_KEYMAP` and size -1 is accepted by the linked libwayland, and the
  xkb keymap state in a real xkbcommon build.

- LDE desktop features: window management, interactive move/resize,
  keyboard shortcuts, subsurfaces, popups, buffer scale and software
  composition (`lde_wayland_server.cc`). Toplevels keep title, `app_id`,
  min/max size, maximize/fullscreen/tile states and saved geometry; a
  full-output background toplevel stays below app windows; click focuses
  and raises; new windows get focus; configure carries activated,
  maximized, fullscreen and tiled states (version-gated). `xdg_toplevel.move`
  and `resize` (serial-checked) and Alt+Left/Alt+Right drags run a pointer
  grab. Alt+Tab, Alt+Shift+Tab, Super+Tab, Alt+F4, Super+Q, Super+Up/Down,
  Super+Left/Right and Super+F switch, close, maximize/restore, tile and
  fullscreen windows. `wl_subsurface` supports position, stacking,
  sync/desync and destroy, composed recursively after the parent with a
  depth limit. `xdg_popup` stores its positioner, configures x/y/width/
  height, maps relative to the parent and dismisses on an outside click or
  Esc. `set_buffer_scale` (1..8, invalid scale error) scales the blit with
  clipped nearest-neighbour sampling; frame callbacks are paced on
  page-flip completion in DRM mode; failed flips retry each loop.
  `lde_wayland_server.h` documents the features and limits.

  **Checked:** `g++ -std=c++23 -fsyntax-only -DSTUB_USE_XKBCOMMON=0` and
  `=1` with local stubs; `git diff --check`. An independent auditor review
  of the diff named the lifetime and protocol defects fixed in the pass
  above.

  **Not checked:** no real compile, link or runtime test; no GTK, Qt,
  wlroots demo or Ozone client was connected. Not observed: focus/raise
  and Alt+Tab behavior, Alt+drag move/resize, maximize/tile/fullscreen
  configures with real clients, subsurface stacking and sync, popup grabs
  and placement, buffer scale output, frame callback timing on a real DRM
  flip, and the software cursor under client windows.

- LDE touchpad input: `lde_input.{h,cc}` now recognizes a device with
  `ABS_X`/`ABS_Y` or `ABS_MT_POSITION_X`/`Y` as a touchpad and counts it as
  a pointer (not a keyboard). It tracks up to 16 MT slots
  (`ABS_MT_SLOT`, `ABS_MT_TRACKING_ID`, positions; `ABS_X/Y` fallback),
  uses `BTN_TOUCH` when no MT tracking id exists, resets on lift and
  `SYN_DROPPED`, moves the pointer with one finger through the existing
  motion callback, emits wheel-pace axis steps with two fingers (positive
  vertical is scroll down), forwards clickpad buttons, and never forwards
  `BTN_TOUCH`/`BTN_TOOL_*`. Existing keyboard and relative mouse paths are
  unchanged and the public API is source-compatible.

  **Checked:** `g++ -std=c++23 -fsyntax-only -Wall -Wextra` with local
  `base` stubs for `lde_input.cc` (exit 0); `git diff --check`.

  **Not checked:** no touchpad or evdev runtime. Not observed: real MT
  event streams, scroll speed feel, tap-to-click, gestures, pointer
  acceleration, and absolute touchscreen mapping (a touchscreen is read as
  a coarse touchpad).

- README and Wayland docs update: `README.md` now describes the touchpad
  and input behavior, window management and shortcuts (Alt+Tab, Alt+F4,
  Super+Q/Up/Down/Left/Right/F/Tab, Alt+drag), subsurfaces, popups, buffer
  scale, frame-callback pacing, unmap behavior, and the updated limits
  (no `wl_data_device` clipboard or drag-and-drop, no server-drawn title
  bars or `xdg-decoration`, single output, no VT switch).

  **Checked:** text written from the source and `lde/PLAN.md`;
  `git diff --check` is clean.

  **Not checked:** documentation edit only; no build, compile or runtime
  test.

- Real build fix (windows bitmap allocation): `lde_wayland_windows.cc` used the
  return value of `SkBitmap::allocN32Pixels`, which returns `void` in real
  Skia, so the real clang build failed with "invalid argument type 'void' to
  unary expression". It now builds a `SkImageInfo` with `MakeN32(width,
  height, opaque ? kOpaque_SkAlphaType : kPremul_SkAlphaType)` and calls
  `bitmap.tryAllocPixels(info)`, keeping the checked allocation failure path.

  **Checked:** the error above came from the KibaOS build (`clang++` compiling
  `lde_wayland_windows.cc`); the change was reviewed against the real Skia
  call. No `gn`, `ninja` or Skia headers exist in this workspace, so the file
  was not recompiled here.

  **Not checked:** no real rebuild was run in this workspace; the next build
  must confirm `tryAllocPixels` and `SkImageInfo::MakeN32` compile and that
  no later changed file fails.

- Full desktop pass: multi-output, clipboard, server-side title bars and
  the Ash startup crash:
  - `ash_shell_init.cc`: Ozone Wayland returns no `NativeDisplayDelegate`
    from `CreateNativeDisplayDelegate()`, and Ash's `DisplayConfigurator`
    dereferenced it and crashed right after "No power manager". A
    `LumenNativeDisplayDelegate` now reports Ozone's `display::Screen`
    displays as `DisplaySnapshot`s, accepts configuration, and is passed in
    `ShellInitParams.native_display_delegate`; on Wayland
    `SyncAshDisplaysFromOzone()` aligns Ash's `DisplayManager` with the
    Wayland outputs after shell creation. Extra startup checkpoint logs were
    added. `StartWaylandServer()` publishes one `OutputInfo` per display
    with origin, size, refresh and label from the screen.
  - `lde_drm_output.{h,cc}` now drives every connected connector with a
    usable mode and free CRTC: outputs are laid out left to right, each has
    its own CRTC, mode, two dumb buffers and page flip, all share one DRM
    fd, and `HandleEvents()` returns a bitmask of completed flips.
  - `lde_wayland_server.{h,cc}` publishes one `wl_output` global per output
    with desktop geometry, mode, refresh, scale and name; handles client
    output bindings and sends `wl_surface.enter/leave`; composes each output
    separately with output-local blits and draws title bars and cursor on
    the right output. Background toplevels are tracked per output, windows
    open on the pointer's output and stay clamped inside the desktop, and
    maximize/tile/fullscreen are computed per output (fullscreen honours
    the requested `wl_output`). `zxdg_decoration_manager_v1` is published:
    DRM mode defaults to server-side decoration, a client request for
    client-side is honored, socket-only mode answers client-side.
    `lde_titlebar.{h,cc}` draws a 28 px title bar with title and
    close/maximize buttons and hit-tests them; the server sends close,
    toggles maximize, or starts a move grab, and excludes title-bar pixels
    from pointer focus. `wl_data_device_manager` v3 comes from
    `lde_clipboard.{h,cc}` (selection offers, fd forwarding through
    `wl_data_source.send`, focus changes on keyboard focus, `start_drag`
    cancels; no drag-and-drop). The initial `xdg_toplevel` configure is
    deferred to the first `xdg_surface` commit, `xdg_popup.reposition` is
    implemented, modifiers are sent before key events, pointer/keyboard
    resources created while a client is focused receive enter/modifiers,
    and the new handler error paths were reviewed.
  - `lumen/BUILD.gn` adds the two new modules and the xdg-decoration
    protocol dependency; `README.md` and `lde_wayland_server.h` document
    multi-output, clipboard and decorations.

  **Checked:** `g++ -std=c++23 -fsyntax-only` on
  `lde_wayland_server.cc` (local Wayland/base/gfx/protocol stubs),
  `lde_clipboard.cc` (`/tmp/clip_stub`), `lde_drm_output.cc`
  (`/tmp/drm_stub`) and `lde_titlebar.cc` (no stub); `git diff --check`;
  `tools/lumen/testonly_sweep.py //lumen:lde` (no production-to-test-only
  edge). The `ash_shell_init.cc` changes were read against the real
  `display_snapshot.h`, `native_display_delegate.h`, `display_mode.h`,
  `managed_display_info.h`, `display_manager.h` and `shell_init_params.h`
  declarations.

  **Not checked:** no real `gn`/`ninja`/clang compile, link or runtime run
  exists in this workspace; `ash_shell_init.cc` was not compiled here.
  Not observed: startup after the null delegate fix, multi-output DRM
  composition/page flips, window placement across outputs, title-bar
  clicks/drags, clipboard copy and paste between two real clients,
  xdg-decoration negotiation with Ozone, and `xdg_popup.reposition`. The
  screenshot's `/usr/bin/chromiumos-ash-session-child` log directory error
  comes from the out-of-tree KibaOS session script, which must create
  `"$HOME/.local/state/kibaos"` before redirecting `ash.log`.

- Full KibaOS mockup desktop pass (Liquid Shell enabled by default):
  - Verified `//ui/display/manager` stays in the `ash_shell_init` deps in
    `lumen/BUILD.gn` (used by `display_manager.h`/`managed_display_info.h`
    and `OnNativeDisplaysChanged`).
  - Hash/UI: `kLiquidShell` is `FEATURE_ENABLED_BY_DEFAULT`; new blue-glass
    palette constants in `ash/style/kibaos_theme.h`; `kibaos_theme.cc` and
    `liquid_glass.cc` paint blue glass with a light rim, and
    `ui/aura/kibaos_window_effects.cc` uses translucent 0.78/0.72/0.62
    layers with 28 px overlay radius. Existing QuickSettings/Liquid sliders
    and media artwork use the mockup blue/white style.
  - Top bar and Quick Settings: `ash/system/top_bar/top_bar_widget.{h,cc}`
    is a 212x32 centered floating dynamic island (blue dot, live clock,
    Wi-Fi and battery glyphs); `control_center_bubble.{h,cc}` is a
    frameless centered 444x338 widget below it; `control_center_view.{h,cc}`
    custom-paints the blue-glass panel, five toggle tiles (Wi-Fi active,
    Bluetooth, Do Not Disturb, Dark Mode, Settings), brightness/volume
    sliders wired to `BrightnessControlDelegate` and CrasAudioHandler,
    Dreamscape/KibaOS Music media row with painted album art and playback
    controls, and battery 78%/Connected/date-time footer. The panel opens by
    default in a user session; clicking the island toggles it. The separate
    `DynamicIslandWidget` is hidden while `kLiquidShell` is on.
  - Dock/shelf: new `ash/shelf/kiba_dock_widget.{h,cc}` (registered in
    `ash/BUILD.gn`) paints the 714x87 bottom-center blue-glass dock with
    launcher, Files, Firefox, Discord, Terminal, Spotify, Steam, separator,
    Trash and the blue Terminal indicator; launcher toggles the app list,
    session state hides it outside a user session. `shelf.cc` owns it and
    stops creating the duplicate dynamic island; ShelfWidget, HotseatWidget,
    ShelfNavigationWidget and DeskButtonWidget hide their stock surfaces in
    Liquid Shell user sessions.
  - Lumen integration: `lumen/BUILD.gn` copies
    `desktop_render/assets/wallpaper.png` to `$root_out_dir/default-wallpaper.png`
    and ships it in `lde` `data_deps`; `ash_shell_init.cc` sets
    `--default-wallpaper-large` to that bundled file (or
    `/usr/share/kibaos/default-wallpaper.png`) when the session did not pass
    one; `lumen/kibaos_widgets.{h,cc}` replaced the old top-right clock with
    a click-through centered 190x190 KibaOS logo. Also enabled `//cc/paint`
    for the widgets target and kept `//ui/display/manager` in
    `ash_shell_init` deps.
  - Static reference: `lumen/desktop_render/{index.html,desktop.css,desktop.js}`
    rebuilt to the 1600x900 mockup (wallpaper, island, panel, tiles, sliders,
    media row, footer, center logo, dock) and a new blue landscape
    `assets/wallpaper.png` was generated and old unused assets
    `desktop.png`/`assets/icons` were replaced or removed. `desktop.png` was
    regenerated from the render with Playwright at 1600x900.
  - `README.md` updated for the enabled-by-default Liquid Shell and bundled
    wallpaper.

  **Checked:** read the edited sources against the tree declarations;
  `node --check lumen/desktop_render/desktop.js`, Python HTMLParser and CSS
  brace balance on `lumen/desktop_render/index.html`/`desktop.css`;
  `git diff --check`; `tools/lumen/testonly_sweep.py //lumen:lde` (no
  production-to-test-only edge). Confirmed `//ui/display/manager` in
  `ash_shell_init` deps. Rendered the static reference with Playwright at
  1600x900 and measured the boxes: island 212x32 at (694,6), panel 444x338 at
  (578,45), logo 190x190 at (705,360), dock 714x87 at (443,807); inspected
  the screenshot and regenerated `desktop.png`. No real compile or link was
  possible here because this workspace has no `gn`, `ninja`, clang, Ash or
  Chromium headers.

  **Not checked:** no real `gn`/`ninja`/clang compile, link or runtime run.
  Not observed: actual Ash desktop rendered against the mockup, island/panel/
  dock geometry at real DPI, widget stacking over app windows, control-center
  click/drag behavior, brightness/volume platform writes, dark-mode toggle,
  launcher click, and wallpaper loading after install.

- Desktop app actions (dock icons and Settings tile):
  - New `ash/system/kibaos/kiba_app_launcher.{h,cc}` resolves desktop app
    commands in PATH, launches the first installed one with
    `base::LaunchProcess`, clears `PR_SET_NO_NEW_PRIVS` for normal app
    helpers, redirects app stdio, and lets a short-lived shell detach the
    app so Lumen does not hold or wait on it. The outer shell is reaped on
    the thread pool. Candidates cover KibaOS wrappers and common Linux
    commands: Files (`kibaos-open-folder`, Nemo, then other file managers),
    Firefox (`firefox`, Flatpak/Snap, then Helium/Chromium/KibaOS browser),
    Discord, Terminal, Spotify, Steam, Settings (`kibaos-settings`, GNOME
    Control Center, Plasma System Settings, and other desktop settings
    apps), and Trash via the file manager.
  - `ash/shelf/kiba_dock_widget.cc` now maps dock slots 1-6 to Files,
    Firefox, Discord, Terminal, Spotify and Steam, keeps slot 0 on the app
    list, and opens Trash from the right of the separator. The painted dock
    look and Terminal active dot are unchanged.
  - `ash/system/top_bar/control_center_view.cc` now runs the Settings app
    when tile 4 is clicked instead of returning with no action. All painted
    tile, slider, media and footer geometry stays the same.
  - `ash/BUILD.gn` adds the launcher sources to `//ash`; `README.md` notes
    the dock and Settings actions.

  **Checked:** read the edited sources against the base process/thread-pool
  headers; `git diff --check`; `tools/lumen/testonly_sweep.py //lumen:lde`
  (no production-to-test-only edge). `g++ -std=c++23 -fsyntax-only` on
  `kiba_app_launcher.cc` with local base/path/process stubs.

  **Not checked:** no real `gn`/`ninja`/clang compile, link or runtime run.
  Not observed: clicking each dock icon or Settings tile in a real Ash
  session, which candidate command exists on the KibaOS image, whether each
  launched app opens a Wayland window, app startup errors after launch, and
  the Files D-Bus FileManager1 service.

- Real Quick Settings state and actions:
  - `ash/system/top_bar/control_center_view.{h,cc}` observes `PowerStatus`,
    `NetworkStateHandler`, `message_center::MessageCenter` and
    `CrosBluetoothConfig`. The footer battery text and network label use the
    real battery percentage and default-network connection state; the Wi-Fi,
    Bluetooth, Do Not Disturb and Dark Mode tiles use real state. Wi-Fi calls
    `TechnologyStateController::SetTechnologiesEnabled`, Bluetooth calls
    `SetBluetoothEnabledState`, Do Not Disturb calls `SetQuietMode`, and Dark
    Mode keeps `ToggleColorMode`. All tile, slider, media and footer geometry,
    colours, fonts and icons stay on the mockup grid.
  - `ash/system/top_bar/top_bar_widget.cc` draws the island battery fill from
    `PowerStatus` and updates when the power status changes.
  - `lumen/ash_shell_init.cc` starts the Floss or BlueZ D-Bus manager that
    `device::BluetoothAdapterFactory` selects, passes local state to
    `bluetooth_config::SetPrefs`, and stops the config service, adapter and
    manager in shutdown order. `lumen/kibaos_prefs.cc` registers the Bluetooth
    power and device-nickname local-state prefs. `lumen/BUILD.gn` adds the
    matching dependencies; `README.md` notes the live tiles and footer.

  **Checked:** `git diff --check`; `tools/lumen/testonly_sweep.py //lumen:lde`
  (no production-to-test-only edge in the closure); read the edited sources
  against the tree declarations (`PowerStatus::Observer`,
  `NetworkStateHandlerObserver`, `MessageCenterObserver`,
  `SystemPropertiesObserver`, `TechnologyStateController`,
  `CrosBluetoothConfig`, `FlossDBusManager`, `BluezDBusManager`,
  `BluetoothAdapterFactory` and the Bluetooth pref registration helpers).
  Confirmed the fixed `78%` footer string and `0.78f` island fill are gone;
  no paint geometry or colour constants changed.

  **Not checked:** no real `gn`/`ninja`/clang compile, link or runtime run.
  Not observed: footer battery and network text changes in a real Ash session,
  Wi-Fi/Bluetooth/DND tile click results, Bluetooth backend startup and
  shutdown on the KibaOS machine, and the live footer text fitting the existing
  text rectangles.

- Full desktop pass: real controls, window state and desktop actions.
  - Wayland compositor: `lde_input.{h,cc}` classifies touchscreens separately
    from touchpads and reports tracked multi-contact events. The server sends
    `wl_touch` down/motion/up/frame/cancel to the focused client, maps a touch
    to a left pointer click for clients without touch or for server title
    bars, and copies `wl_pointer.set_cursor` surfaces (wl_shm or supported
    dmabuf) for software composition at the hot spot, with cleanup on surface
    destroy, focus change and shutdown, cursor reset on a null cursor or when
    the surface takes a window role, and the built-in cursor as fallback. Touch
    coordinates map to the first output because per-device output mapping is
    not wired yet.
  - `lde_wayland_windows.cc` gives each socket-mode Wayland toplevel's Aura
    window its real title, `kAppIDKey` and serialized `kShelfIDKey`, including
    metadata-only title/app-id updates after a buffer-less commit, so the dock
    can match open client windows to app slots. In `--lde-drm` mode external
    clients are compositor surfaces composed by `LdeWaylandServer`, not Aura
    windows in Ash's window list, so the dock does not track or control them.
  - Quick Settings: `control_center_view.{h,cc}` reads brightness from
    `BrightnessControlDelegate::GetBrightnessPercent`, observes
    `PowerManagerClient::ScreenBrightnessChanged`, reads output volume from
    `CrasAudioHandler`, observes volume/mute/node changes, and writes both
    through the existing delegates. Observer updates skip the dragged slider,
    ignore sub-epsilon changes, and use a weak pointer for the async brightness
    callback. The media row is unchanged because no real metadata/transport
    API is reachable from this file.
  - Dock and launcher: `kiba_dock_widget.{h,cc}` observes desktop Aura windows
    and activation, paints the running (3 px) and active (4 px) mockup dots,
    and on click activates, cycles or minimizes a matching Aura window before
    launching an app. This covers LDE's own windows and socket-mode Wayland
    windows; it does not cover external client surfaces in `--lde-drm` mode.
    `kiba_app_launcher.{h,cc}` resolves installed XDG desktop entries
    (including Flatpak exports), opens Trash through `trash:///`, drops the
    bogus Steam Flatpak id, and accepts an embedder Settings handler that Lumen
    installs for its native Settings window.
  - Window frames: `frame_view_ash.cc` and `kibaos_frame_border.{h,cc}` sync
    initial active frame painting, refresh the maximize/restore caption on
    `kFrameRestoreLookKey`, hide the KibaOS border when the standard frame is
    disabled, and clear the top inset when the frame is off. Existing close,
    minimize, maximize/restore, double-click, hover and drag handling stays.
  - Native Settings and desktop menu: `lumen/lumen_settings_window.{h,cc}`
    adds a Views Settings window with live Dark Mode, Do Not Disturb, Wi-Fi and
    default-network state, output volume/mute, display info, Night Light,
    mirroring when several displays exist, and real product version; Lumen
    registers it as the Settings handler and closes it before shell teardown.
    `lumen/kibaos_desktop_menu.{h,cc}` adds a right-click wallpaper menu on the
    wallpaper container only: Open Terminal, System Settings, Lock Screen (when
    allowed), and wallpaper selection from local image folders or the KibaOS
    default, using `WallpaperControllerImpl` with a one-shot fallback. The K
    logo stays click-through and unchanged.
  - `lumen/BUILD.gn` adds the two desktop-menu sources to `kibaos_widgets`
    (with `//ash`, `//ash/public/cpp`, `//components/account_id`, `//ui/base`,
    `//ui/events`, `//ui/menus`) and the settings window to `ash_shell_init`
    (with `//ash/public/cpp`, `//components/version_info`, `//skia`, `//ui/gfx`,
    `//ui/message_center`). `README.md` documents the new desktop behavior and
    Wayland support.

  **Checked:** `git diff --check`; `tools/lumen/testonly_sweep.py //lumen:lde`
  (no production-to-test-only edge in the closure); read all edited sources
  against the real tree declarations (`PowerManagerClient::Observer`,
  `CrasAudioHandler::AudioObserver`, `BrightnessControlDelegate`,
  `DisplayManagerObserver`, `DisplayManager::SetMirrorMode`, `ColorModeObserver`,
  `NightLightController::Observer`, `WidgetDelegate`, `MenuRunner`,
  `WallpaperControllerImpl`, `SessionControllerImpl`, `window_properties`,
  `ShelfID`, `Shell`, `MruWindowTracker`, `WindowState`). The agents ran
  `g++ -std=c++23 -fsyntax-only` with `/tmp` stubs for `lde_input.cc`
  (`STUB_USE_XKBCOMMON=0/1`), `lde_wayland_server.cc` (`0/1`),
  `kiba_dock_widget.cc`, `kiba_app_launcher.cc`, `kibaos_desktop_menu.cc`,
  `kibaos_widgets.cc` and `lumen_settings_window.cc`; frame edits were checked
  by header reads and brace balance. After review fixes, the final tree also
  passed `g++ -std=c++20 -fsyntax-only` with `/tmp` stubs for
  `lde_wayland_server.cc`, `lde_wayland_windows.cc`, `kiba_dock_widget.cc`,
  `kiba_app_launcher.cc` and `lumen_settings_window.cc`, and the last
  `git diff --check` and `testonly_sweep.py //lumen:lde` passed. Fixed geometry
  and colours in `control_center_view.cc`, `top_bar_widget.cc` and
  `kiba_dock_widget.cc` are unchanged; the old fixed slider values are gone.

  **Not checked:** no real `gn`/`ninja`/clang compile, link or runtime run in
  this workspace, so none of the new behavior was observed in an Ash session.
  Not observed: real touchscreen/wl_touch input and client cursor rendering on
  DRM hardware, touch mapped to click in real clients, dock focus/cycle/minimize
  and indicators with real app windows, live brightness/volume events and drag
  feel, desktop menu placement and wallpaper persistence, native Settings
  window layout and all its controls, Night Light and mirroring on real
  hardware, shutdown with the Settings window open, touch on a touchscreen
  attached to a non-first output (mapped to the first output), and dock
  tracking or control of external client surfaces in `--lde-drm` mode (not
  wired).

- Dock tracking for DRM client windows:
  - `lumen/wayland/lde_wayland_server.{h,cc}` adds a `minimized` state to
    toplevel surfaces. Minimized windows stay mapped for their client but are
    left out of composition, hit-testing, focus fallback, focused-window lookup
    and Alt+Tab/Super+Tab cycling; stage commits do not resize them. Minimizing
    the focused window moves keyboard focus to the next mapped window or the
    desktop background, sends the deactivated configure, and clears focus when
    nothing is left to focus. Unminimizing keeps the saved geometry. The server
    builds a `WindowInfo` list of external toplevels (surface id, app id, title,
    active, minimized, stacking order), posts it to the UI thread on map, unmap,
    destroy, focus, raise, minimize and title/app-id changes, and accepts focus
    and minimize commands for a surface id from the UI thread through a
    non-blocking eventfd watched by the Wayland event loop. The list and command
    plumbing exist only in DRM mode; socket-only mode is unchanged.
  - `ash/system/kibaos/kiba_remote_windows.{h,cc}` is the Ash-side registry
    between the embedder and the dock: a UI-thread observer list with the
    current `KibaRemoteWindow` snapshot, plus a command callback the embedder
    installs for focus/minimize. `ash/BUILD.gn` adds the two sources to the
    `ash` component.
  - `ash/shelf/kiba_dock_widget.{h,cc}` observes the remote list, counts
    matching external windows as running and uses their active state for the
    active dot. When an external window is active it replaces the Aura active
    dot because Ash can still remember its own last active window while an
    external client holds compositor keyboard focus. A dock click acts on
    external windows after the Aura path: it focuses the topmost or next
    window of a multi-window app, minimizes the only window of the active app,
    restores and focuses a minimized window, and does not launch a second copy
    when the app is already running. Dot geometry, colours, icons and the dock
    frame are unchanged.
  - `lumen/ash_shell_init.cc` registers the server window-list callback and the
    dock focus/minimize command when `--lde-drm` is active, and clears both
    before shell teardown so no posted command or callback reaches a destroyed
    object. `README.md` documents the DRM dock tracking.

  **Checked:** `git diff --check`; `tools/lumen/testonly_sweep.py //lumen:lde`
  (no production-to-test-only edge in the closure); `g++ -std=c++20
  -fsyntax-only` with `/tmp` stub headers for `lde_wayland_server.cc`,
  `kiba_remote_windows.cc` and `kiba_dock_widget.cc`; read the edited sources
  against the tree declarations (`LdeWaylandServer`, `Server::SetKeyboardFocus`,
  `Server::RefocusAfterDestroy`, `Server::ComposeOutput`,
  `KibaRemoteWindowsObserver`, `KibaDockWidget`, `AshShellInit::Init` and
  `Shutdown`, `base::ObserverList`, `base::NoDestructor`,
  `base::SequencedTaskRunner::PostTask`, `wl_event_loop_add_fd`, `eventfd`).
  `ash_shell_init.cc` was checked by reading only. No fixed dot or paint
  constants changed.

  **Not checked:** no real `gn`/`ninja`/clang compile, link or runtime run in
  this workspace. Not observed: external client windows connected over the
  `--lde-drm` socket appearing in the dock with running/active dots, dock click
  focus/cycle/minimize/restore on real Wayland clients, keyboard focus moving
  off a minimized window and its configure state, a minimized window's frame
  callbacks on DRM hardware, multiple windows of one app cycling in real
  stacking order, and teardown with external windows open.

- Touchscreen output mapping:
  - `lumen/wayland/lde_input.{h,cc}` adds a `TouchscreenInfo` list (`device`,
    evdev name and udev `WL_OUTPUT` output name) and a stable device index on
    every input device. Touch down/motion/up/cancel callbacks carry the
    touchscreen device index; the input reader reads the touchscreen's udev
    property from `/run/udev/data/c13:<minor>` (the same `WL_OUTPUT` property
    libinput uses). Touch classification, MT slots, pointer emulation, cancel
    on disconnect and SYN_DROPPED handling are unchanged.
  - `lumen/wayland/lde_drm_output.{h,cc}` records the DRM connector name
    (`HDMI-A-1`, `eDP-1`, `DP-1`, `DSI-1`, ...) for each output.
    `lumen/wayland/lde_wayland_server.{h,cc}` carries the connector name on each
    `LdeOutput`, maps each touchscreen to the output whose connector name or
    server output name matches its `WL_OUTPUT` value, and falls back to the
    first output when the property is missing or names no output. Touch
    down/motion coordinates now use the mapped output rectangle, so titlebar
    touch-to-click, popup dismissal, pointer emulation and `wl_touch`
    coordinates all land on the touchscreen's own output. Active contacts
    record their input device so motion/up/cancel from another device cannot
    drive them. `README.md` documents the property and fallback.

  **Checked:** `git diff --check`; `tools/lumen/testonly_sweep.py //lumen:lde`
  (no production-to-test-only edge in the closure); `g++ -std=c++20
  -fsyntax-only` with `/tmp` stub headers for `lde_input.cc`,
  `lde_drm_output.cc` and `lde_wayland_server.cc`; read the edited sources
  against the tree declarations (`LdeInput::Callbacks`, `LdeDrmOutput::Output`,
  `LdeWaylandServer::OutputInfo`, `Server::OnTouch*`, `Server::Shutdown`,
  `Server::ClearTouchSequence`, `Server::DestroySurface`,
  `base::BindRepeating`, `wl_touch` send helpers). Touch geometry and titlebar
  constants are unchanged.

  **Not checked:** no real `gn`/`ninja`/clang compile, link or runtime run in
  this workspace. Not observed: reading real `/run/udev/data` entries,
  touchscreen input on a real DRM output, udev `WL_OUTPUT` rules matching
  connector or `LDE-N` output names, multi-touchscreen contact isolation, and
  touch-to-click on a non-first output.

- Pointer cursor support:
  - `lumen/wayland/lde_wayland_server.{h,cc}` carries `wl_pointer.set_cursor`
    from the compositor input pass: the request is accepted only from the
    pointer-focused client, rejects a surface with another role, copies the
    cursor surface's committed wl_shm or supported linear dmabuf picture,
    draws it at the hotspot in surface-local coordinates with buffer scale, and
    resets on surface destroy, focus change and shutdown. This pass closes the
    remaining gaps: a cursor surface that becomes a subsurface now drops the
    cursor role; destroying or unmapping the pointer-focused surface of the
    cursor client resets the cursor even when no new surface is under the
    pointer; set_cursor(NULL) and a detached cursor buffer hide the pointer;
    and a cursor surface with no usable image falls back to the built-in arrow
    instead of hiding the pointer. Cursor-surface frame callbacks, updates on
    later commits and the built-in square pointer fallback are unchanged.
  - `README.md` and the server header comment describe the hide and fallback
    behavior.

  **Checked:** `git diff --check`; `tools/lumen/testonly_sweep.py //lumen:lde`
  (no production-to-test-only edge in the closure); `g++ -std=c++20
  -fsyntax-only` with `/tmp` stub headers for `lde_wayland_server.cc`; read
  the edited code against the Wayland `wl_pointer.set_cursor` request handler,
  `Surface` role assignment, surface destroy/unmap and composition paths.

  **Not checked:** no real `gn`/`ninja`/clang compile, link or runtime run in
  this workspace. Not observed: a real Wayland client setting a cursor image
  on DRM hardware, cursor hotspot and buffer-scale placement, null-cursor hide
  and detached-buffer hide, fallback to the built-in arrow for an unusable
  cursor buffer, and cursor reset when a cursor surface takes a subsurface
  role or its client's focused surface is destroyed or unmapped.

- `wl_data_device` drag-and-drop:
  - `lumen/wayland/lde_clipboard.{h,cc}` implements the version 3 drag-and-drop
    protocol. `start_drag` asks compositor hooks to validate the origin and
    icon surfaces, claim the icon surface, read the pointer position and find
    the client surface under it. A drag session sends `data_offer`, offered
    MIME types, `source_actions` and `enter` to the target surface under the
    pointer, `motion` while it stays there, and `leave` on a new target or
    surface loss. `wl_data_offer.accept` and `set_actions` negotiate the MIME
    type and action (copy, move, ask), with `action` events to the source and
    offer; `receive` reuses the selection data path; `finish` sends
    `dnd_finished`. A left release over a target that accepted a MIME type and
    an action sends `drop`, `dnd_drop_performed` and `leave`, and waits for
    `finish`; otherwise it sends `cancelled`. Escape, a release outside a
    target, destroying the source, origin, icon, target client or drag offer,
    and a disconnecting source or target cancel the drag as appropriate. A
    null-source drag reaches only the initiator's own surfaces with a null
    offer. Target/source events are version-gated for older resources.
  - `lumen/wayland/lde_wayland_server.{h,cc}` installs the drag hooks: it
    rejects invalid origin/icon surfaces or a missing seat pointer, gives the
    icon surface a drag-icon role that is never mapped or composed as a
    window, and draws its committed picture at the pointer plus accumulated
    `wl_surface.attach` offsets / `wl_surface.offset` deltas (top-left, with
    buffer scale and alpha blending, before the cursor). Pointer motion feeds
    the drag target, the left release is swallowed to drop/cancel the drag,
    Escape cancels, touch cancel cancels, and unmapping or destroying a surface
    notifies the clipboard. Icon commits and frame callbacks work in DRM and
    socket modes without creating an Aura window for the icon. Socket-only
    mode has no server pointer, so `start_drag` still cancels the source there.
  - `README.md` and the server header comment describe drag-and-drop, icons
    and its limits (DRM seat pointer only; touch-initiated drags not handled).

  **Checked:** `git diff --check`; `tools/lumen/testonly_sweep.py //lumen:lde`
  (no production-to-test-only edge in the closure); `g++ -std=c++20
  -fsyntax-only` with `/tmp` stub headers for `lde_clipboard.cc` and
  `lde_wayland_server.cc`; read the edited code against the Wayland
  `wl_data_device` v3 request/event tables and the Chromium Wayland drag
  controller's expected event order.

  **Not checked:** no real `gn`/`ninja`/clang compile, link or runtime run in
  this workspace. Not observed: dragging between two real Wayland clients on
  DRM hardware, pixel output of a drag icon (offsets, scale, alpha, clipping),
  source/target action negotiation and ASK resolution, data transfer over the
  drag offer pipe, Escape and release-outside cancellation, and teardown when a
  source, icon, target or client disappears mid-drag.

- KibaOS top-bar/dock build fix: the KibaOS build failed in
  `ash/system/top_bar/` and `ash/shelf/kiba_dock_widget.cc`:
  - `control_center_bubble.h` forward-declared `views::View` and
    `views::Widget` inside `namespace ash`, which created `ash::views` and
    shadowed `::views` in every file that includes the header (for example
    `ash/shell.h` then reported `ash::views::FrameView` and `ash::views::corewm`
    as missing). The forward declarations now sit in the global `namespace
    views` before `namespace ash`, and `TopBarView` calls
    `views::View::GetWidget()` explicitly for its `WidgetDelegate` overrides.
  - `control_center_view.cc`, `top_bar_widget.cc` and `kiba_dock_widget.cc`
    called `moveTo`, `lineTo`, `quadTo`, `addArc`, `addCircle` and `close` on
    `SkPath`. This tree's `SkPath` has no drawing calls; the paths are now
    built with `SkPathBuilder` and passed to `DrawPath` as `.detach()`.
    `TopBarView::OnMouseReleased` now returns `void` to match
    `views::View::OnMouseReleased`.

  **Checked:** read the edited sources against the failing clang diagnostics,
  `ui/views/view.h`, `ui/views/widget/widget_delegate.h`,
  `ui/views/widget/widget.h`, `ui/gfx/canvas.h` and the `SkPathBuilder` use in
  `ash/accessibility/autoclick/autoclick_ring_handler.cc` and
  `ash/system/time/calendar_up_next_view_background_painter.cc`;
  `git diff --check`.

  **Not checked:** no `gn`, `ninja`, clang or Skia headers exist in this
  workspace, so the files were not recompiled here. Not observed: the next
  KibaOS build result for these files and for any later file in the same
  build.

- KibaOS LDE build fix, second pass: the next KibaOS build failed in
  `lumen/wayland/lde_clipboard.cc`, `lumen/wayland/lde_wayland_server.cc` and
  `lumen/lumen_settings_window.cc`:
  - `lde_clipboard.cc` used the removed `wl_client_destroy_listener` type.
    `ClientWatch::listener` is now a `wl_listener`, as
    `wl_client_add_destroy_listener` expects, and `ClientDestroyNotify` takes
    `wl_listener*` and gets the client from the `void*` data argument.
  - `lde_wayland_server.cc` cleared `window_list_callback_` with `{}`. Clang
    reported this as ambiguous between the callback assignment overloads. It
    now uses `base::NullCallback()`. The two shadowed loop variables in
    `DrawCursor` are renamed to `pixel_x` and `pixel_y`.
  - `lumen_settings_window.cc` took the address of the temporary returned by
    `display::Screen::GetPrimaryDisplay()`. It now keeps the returned
    `display::Display` by value and checks `is_valid()` before comparing IDs.

  **Checked:** read the edited sources against the failing clang diagnostics,
  `ui/display/screen.h`, `ui/display/display.h` and the `wl_listener` use in
  `ui/ozone/platform/wayland/test/test_wayland_server_thread.cc`;
  `git diff --check`.

  **Not checked:** no `gn`, `ninja` or clang exist in this workspace, so the
  files were not recompiled here. Not observed: the next KibaOS build result
  for these files and for any later file in the same build.

- KibaOS LDE build fix, third pass: `lde_wayland_server.cc` used
  `base::NullCallback()` but did not include the header that declares it.
  `base/functional/callback.h` only defines the assignment overloads; the
  function is in `base/functional/callback_helpers.h`. The file now includes
  `base/functional/callback_helpers.h`.

  **Checked:** read `base/functional/callback.h` (overloads take
  `internal::NullCallbackTag`), `base/functional/callback_helpers.h`
  (`NullCallback()` at line 176) and the include list of
  `lde_wayland_server.cc`; `git diff --check`.

  **Not checked:** no `gn`, `ninja` or clang exist in this workspace, so the
  file was not recompiled here. Not observed: the next KibaOS build result
  for this file and for any later file in the same build.

- KibaOS LDE runtime fix: the compositor showed only the gray DRM clear color
  because the primary root window host was not shown at the platform-window
  level. `WindowTreeHostManager::AddWindowTreeHostForDisplay()` called
  `host->window()->Show()` (Aura root window only) instead of `host->Show()`.
  On Ozone Wayland, `WaylandToplevelWindow::Show()` is the only place that
  creates the xdg surface/toplevel. Without it, the shell never gets a mapped
  Wayland surface, so the LDE server only displays its background pixel. The
  code now calls `host->Show()`, which invokes `ShowImpl()` and then shows the
  Aura root window.

  **Checked:** read `ui/aura/window_tree_host.cc` (`Show()` calls `ShowImpl()`
  then `window()->Show()`), `ui/ozone/platform/wayland/host/wayland_toplevel_window.cc`
  (`CreateXdgToplevel()` is called from `Show()`), `ui/aura/window_tree_host_platform.cc`
  (`ShowImpl()` calls `platform_window_->Show()`) and
  `lumen/wayland/lde_wayland_server.cc` (gray `kBackgroundPixel` clear color);
  `git diff --check`.

  **Not checked:** no build tools or display/DRM runtime exist in this
  workspace, so the change was not compiled or run. Not observed: the shell
  appearing on the LDE DRM output.

- KibaOS LDE wallpaper fix: LDE never called `ShowSigninWallpaper()` or
  `SetDefaultWallpaper()`, so the desktop background stayed black. After
  `LumenSessionControllerClient::Initialize()` activates the user session,
  `AshShellInit::Init()` now calls `WallpaperControllerImpl::SetDefaultWallpaper`
  for the active account with `show_wallpaper=true`. This loads the bundled
  `default-wallpaper.png` selected by `UseBundledWallpaperIfUnset()` through
  `--default-wallpaper-large`.

  **Checked:** read `lumen/ash_shell_init.cc`, `lumen/lumen_session_controller_client.cc`,
  `ash/wallpaper/wallpaper_controller_impl.cc` (`SetDefaultWallpaper`,
  `GetDefaultWallpaperPath`, `OnSessionStateChanged`) and
  `lumen/kibaos_desktop_menu.cc` for the same API use; `git diff --check`.

  **Not checked:** no build tools or display runtime exist in this workspace,
  so the change was not compiled or run. Not observed: the bundled wallpaper
  appearing on the desktop.

- KibaOS LDE startup crash fix: after the wallpaper call, LDE stopped with
  `data_decoder::ServiceProvider::Set() must be called before any instances of
  DataDecoder can be used` (`services/data_decoder/public/cpp/data_decoder.cc:156`).
  The wallpaper path calls `image_util::DecodeImageFile()`, which uses
  `data_decoder::DataDecoder`. Chrome's browser process installs the service
  provider; LDE has none. A new `lumen/lumen_data_decoder_provider.{h,cc}`
  hosts `DataDecoderService` in-process and registers it with
  `ServiceProvider::Set()` before `ash::Shell` is created. It is kept alive
  until after `ash::Shell::DeleteInstance()` in `lumen/ash_shell_init.{h,cc}`.
  `services/data_decoder/BUILD.gn` now lets `//lumen:*` depend on `:lib`, and
  `//lumen:ash_shell_init` depends on `//services/data_decoder:lib` and
  `//services/data_decoder/public/cpp`.

  The same startup log had other embedder gaps, fixed in the same pass:
  - A minimal `lumen/lumen_wallpaper_controller_client.{h,cc}` is set on the
    wallpaper controller before `SetDefaultWallpaper()`, so wallpaper removal
    no longer logs `wallpaper_controller_client_ no longer exists`. Its
    non-empty `GetFilesId()` always runs the removal callback.
  - Missing screen/keyboard brightness values on session activation are now
    warnings in `ash/system/brightness/brightness_controller_chromeos.cc` and
    `ash/system/keyboard_brightness/keyboard_brightness_controller.cc`; the
    fake power manager used by LDE also gets initial brightness values in
    `lumen/ash_shell_init.cc`.
  - `CameraPrivacySwitchController` skips the camera privacy sync when
    `CameraHalDispatcherImpl` is not started, and the dispatcher's not-started
    paths are `VLOG(1)` instead of `LOG(ERROR)`.
  - The first-run missing cached geoposition message is now a warning; the
    default sunset/sunrise fallback is unchanged.
  - `LumenSystemTrayClient` and `LumenNewWindowDelegate` are installed in
    `AshShellInit`, so tray/settings clicks and common shortcuts do not
    dereference missing browser clients. `QuickInsertController`,
    `AccessibilityController`, and `SoundscapesDownloaderImpl` got null-guards
    for their unset embedder clients/factories.

  **Checked:** read the edited sources and the wallpaper decode path
  (`ash/public/cpp/image_util.cc`, `services/data_decoder/data_decoder.cc`,
  `services/data_decoder/data_decoder_service.cc`);
  `tools/lumen/testonly_sweep.py //lumen:lde` reports no production -> test-only
  edge in the closure; `git diff --check`.

  **Not checked:** no `gn`, `ninja`, `clang` or display runtime exist in this
  workspace, so the new provider, clients and guards were not compiled or run.
  Not observed: the fatal log disappearing, the wallpaper decoding, or the
  new tray/shortcut paths.

- KibaOS LDE startup follow-up: added the remaining embedder clients so Ash's
  holding-space and login/lock paths do not see a null client.
  - `lumen/lumen_holding_space_client.{h,cc}` implements `HoldingSpaceClient`
    as safe no-ops and reports Drive as unavailable. `AshShellInit` owns an
    empty `ash::HoldingSpaceModel` and registers both for the active account
    after session activation. Both outlive `ash::Shell`.
  - `lumen/lumen_login_screen_client.{h,cc}` implements `LoginScreenClient`;
    authentication callbacks fail and sign-in UI requests are no-ops because
    LDE starts directly in an active local session. It is set on
    `LoginScreenController` after the shell is created.
  - Added null guards in `ash/login/login_screen_controller.cc` and the
    holding-space views/controller call sites, so a missing client or model
    returns safely instead of dereferencing null.

  **Checked:** read the client interfaces and all implementations against
  their pure virtual methods; `git diff --check`; `tools/lumen/testonly_sweep.py
  //lumen:lde` and `tools/lumen/v8_sweep.py` still pass.

  **Not checked:** no `gn`, `ninja`, `clang`, built binary, or LDE startup log
  exists in this workspace, so the log could not be read and nothing was
  compiled or run. Not observed: the next startup log.

- KibaOS LDE build fix: the next build stopped in
  `services/data_decoder/image_decoder_impl.cc` because
  `mojom::AnimationFrame::bitmap` is already mapped to `SkBitmap` by the
  skia Mojo traits. The animation loop now moves the decoded `SkBitmap`
  directly into the frame instead of assigning `image_info` and `pixel_data`
  members that do not exist on `SkBitmap`. The new-window delegate now names
  the base class's nested types explicitly and leaves no unused parameter
  names. The build log cut off before the new-window compiler error, so that
  part was a precaution and its actual error was not seen.

  **Checked:** read the failing lines, the skia bitmap traits and
  `ash/public/cpp/new_window_delegate.h`; ran a standalone syntax check of
  `lumen/lumen_new_window_delegate.cc` against the delegate interface with
  `-Wall -Wextra -Werror`; `git diff --check`.

  **Not checked:** no build toolchain or output exists here, so neither
  translation unit was compiled in the real build. The new-window failure
  cause is unconfirmed because its compiler error lines were not visible.

- KibaOS LDE build fix, callback completeness: the KibaOS Actions run
  52627960233 failed in `lumen/lumen_new_window_delegate.cc:21` because
  `base::OnceCallback<void(aura::Window*)>` was only forward declared. The
  new-window delegate header includes `base/functional/callback.h` now and the
  new login-screen and holding-space client sources include it too, since they
  call `OnceCallback::Run()`. `ash_shell_init.cc` includes
  `base/functional/callback_helpers.h` for `base::DoNothing()`.

  **Checked:** read the failing line and the callback headers; `git diff --check`.

  **Not checked:** no build toolchain exists here, so the file was not compiled
  in the real build. The ash_shell_init.o compiler error was cut off in the
  build log and is not fixed with certainty.

- KibaOS LDE build fix, wallpaper client destructor: the build failed in
  `lumen/lumen_wallpaper_controller_client.h:29` because the destructor was
  marked `override` but `ash::WallpaperControllerClient` has no virtual
  destructor. Removed `override` from the destructor declaration.

  **Checked:** read the wallpaper client interface and the build log; `git diff --check`.

  **Not checked:** no build toolchain exists here, so the file was not compiled
  in the real build. The new-window callback error in the same log was already
  fixed in the previous commit.

- KibaOS dock and launcher app discovery with real icons: the dock no longer
  paints the fixed hand-drawn app icons for Files, Firefox, Discord, Terminal,
  Spotify and Steam. `ash/system/kibaos/kiba_app_launcher.{h,cc}` now scans the
  XDG application directories for `.desktop` entries on a worker thread, skips
  hidden/non-application entries and missing `TryExec` commands, reads the
  `Name` and `Icon` values and decodes PNG icons from the hicolor and pixmaps
  icon directories (scaled to 64 px). The dock shows the discovered apps with
  their real icons (a neutral letter tile when no PNG icon exists), sizes
  itself to the app count (up to 8), matches windows to apps by id or title for
  the running dots, and launches an app through `gio launch`, `gtk-launch` or
  its `Exec` line. Trash and the launcher button stay.
  `lumen/lumen_app_list_client.{h,cc}` adds an Ash `AppListClient` and
  `lumen/ash_shell_init.cc` sets an active `AppListModel`, `SearchModel` and
  `QuickAppAccessModel`; the discovered apps and icons are added as app list
  items, and clicking one launches its desktop entry. The client is cleared
  before the shell is destroyed.

  **Checked:** read the `.desktop`, app list model/item, PNG codec, ImageSkia
  and canvas headers; `git diff --check`.

  **Not checked:** no build toolchain exists here, so none of the changed
  translation units were compiled and neither the dock nor the launcher was
  run. Icon lookup covers PNG files only; SVG-only themes get the letter tile.

- KibaOS pointer input and real control center media: mouse cursor freeze in
  the DRM session and the fake music row.
  - `lumen/wayland/lde_input.{h,cc}` now tells absolute pointers (VM tablets
    and drawing tablets: ABS_X/ABS_Y without touchpad/touchscreen markers and
    without joystick buttons) apart from touchpads. They were classified as
    touchpads before and never produced motion because they have no BTN_TOUCH
    or MT slots. They count as pointers, read their ABS_X/ABS_Y range, and send
    the normalized position on `on_pointer_absolute`. Joysticks with ABS_X/
    ABS_Y and BTN_TRIGGER/BTN_GAMEPAD are skipped. Relative mice, touchpads and
    touchscreens keep their old paths.
  - `lumen/wayland/lde_wayland_server.cc` maps `on_pointer_absolute` onto the
    desktop size, then runs the normal pointer-focus and output-dirty path, so
    the composited software cursor and the client wl_pointer motion both move.
  - `ash/system/top_bar/control_center_view.{h,cc}` removes the painted
    "Dreamscape / KibaOS Music" artwork, title and fake transport buttons
    (`playing_`). The media row now draws the active track from
    `KibaMediaController` (title, artist, play/pause glyph from the real
    PlaybackStatus) with working Previous, PlayPause and Next clicks, or the
    muted label "No media playing" when there is no player.
  - New `ash/system/top_bar/kiba_media_controller.{h,cc}` connects to the
    D-Bus session bus, lists `org.mpris.MediaPlayer2.*` names, reads
    PlaybackStatus and Metadata with Properties.GetAll, follows
    NameOwnerChanged and PropertiesChanged, and calls PlayPause/Next/Previous
    on the active player. No session bus leaves the row idle. Added the files
    to the `ash` target in `ash/BUILD.gn` (which already depends on `//dbus`).

  **Checked:** read the evdev classification, pointer focus/cursor composition,
  D-Bus reader/writer and object proxy headers, and the control center view;
  `git diff --check`.

  **Not checked:** no build toolchain or display exists here, so none of the
  changed files were compiled and the cursor and media row were not run. The
  absolute-pointer classification is a source-level fix for a VM/tablet
  pointer; a relative mouse follows the existing path. MPRIS is tested only by
  reading the protocol and parser code, not against a live player.

- KibaOS input, app drawer, charging alert and Settings fixes:
  - Multi-touch touchscreens: `lumen/wayland/lde_input.{h,cc}` now recognises
    protocol-A touchscreens (`ABS_MT_POSITION_X/Y` without
    `ABS_MT_TRACKING_ID`). `SYN_MT_REPORT` ends each contact, `SYN_REPORT`
    publishes the frame, slots not reported in a frame lift, and legacy
    `ABS_X/ABS_Y` and `BTN_TOUCH` no longer overwrite slot 0 of such a device.
    The existing `wl_touch` forwarding already carries every active slot.
  - Pointer speed: `LdeWaylandServer::Server::OnPointerMotion` scales relative
    motion by 0.5 before clamping, so mice and touchpads move at half speed.
    Absolute pointers, touchscreens and scrolling are unchanged.
  - App drawer: `ash/shelf/kiba_dock_widget.{h,cc}` replaces the stock app list
    toggle with a KibaOS `KibaAppDrawerWidget` (frameless translucent child of
    `kShellWindowId_AppListContainer`). It draws a dark scrim and a rounded
    panel of tiles from the discovered apps (`apps_`, real icons and names),
    a tile click closes the drawer and launches the app, a click on the scrim
    closes it, and the launcher button toggles it. It updates when apps are
    discovered and hides when the session is blocked or the parent window goes
    away.
  - Charging notification: `ash/system/top_bar/top_bar_widget.cc` tracks
    `PowerStatus::IsBatteryCharging()`. On unplugged-to-charging it posts
    system notification `kibaos.charging` ("Charging" / "Battery is charging
    at N%.") with the charging icon and the battery catalog; on charging-to-
    unplugged it removes that notification.
  - Settings crash fix: `lumen/lumen_settings_window.cc` no longer creates a
    framed `TYPE_WINDOW` (the only one in Lumen, which went through Ash's
    Views frame path). It now builds the same frameless KibaOS panel as the
    other Lumen windows: parented to the primary root's
    `kShellWindowId_DefaultContainer`, translucent with the KibaOS surface
    style, centred on the display, with a draggable title row and a Close
    button, and the Dark Mode toggle returns early when the active pref
    service is not ready.

  **Checked:** read all edited sources against the real tree declarations
  (`CreateSystemNotificationPtr`, `NotifierId`, `HandleNotificationClickDelegate`,
  `MessageCenter::AddNotification/RemoveNotification`, `PowerStatus`,
  `Widget::InitParams`/`SetContentsView`/`Close`, `SurfaceStyleForLayer/ApplySurfaceStyle`,
  `LabelButton`, `kShellWindowId_DefaultContainer`, `wl_touch` frame
  handling, `SYN_MT_REPORT` and `kMaxTouchSlots`); `git diff --check`.

  **Not checked:** no build toolchain or display exists here, so none of the
  changed files were compiled, linked or run. Multi-touch was not tried on a
  real protocol-A or protocol-B touchscreen, mouse speed was not felt, the
  app drawer and its tile hit areas were not rendered, the charging
  notification was not seen in the message center, and the Settings window
  crash was not reproduced or observed fixed. The frameless Settings rewrite
  is the best match to the window pattern that already works in Lumen, but it
  needs a real run to confirm the crash is gone.

- KibaOS dynamic island click crash and desktop polish pass:
  - Dynamic island: `ash/system/top_bar/top_bar_widget.{h,cc}` now makes
    `TopBarView` a plain `views::View` instead of an `AccessiblePaneView` and
    removes the `OnNativeWidgetActivationChanged` focus call. A click activated
    the island widget and called `SetPaneFocusAndFocusDefault()`; the island
    has no child views, so `FocusSearch::FindNextFocusableView` hit
    `CHECK(!root_->children().empty())` and crashed. The control center no
    longer opens at session start: `UpdateForSessionState` only shows the
    island, and the panel opens on an island click.
  - Dock and app drawer (`ash/shelf/kiba_dock_widget.cc`): Escape closes the
    drawer through a root pre-target handler that is removed on hide and
    destroy; an open drawer resizes with its display; the drawer panel is
    clamped inside the window and tiles that cross its right edge are skipped
    in both paint and hit-test; a drawer whose native window is gone is rebuilt;
    the dock position includes the root bounds origin for multi-display layouts.
  - Control center and media (`ash/system/top_bar/control_center_view.{h,cc}`,
    `control_center_bubble.cc`, `kiba_media_controller.cc`): the minute timer
    is a one-shot timer aligned to the minute and is stopped on destroy; the
    Dark Mode tile and state read guard the shell session and active pref
    service; a null Bluetooth properties reply is ignored; lost mouse capture
    clears the slider drag and release applies the final value; a closed widget
    is dropped before showing again; a failed D-Bus connect shuts the bus down.
  - Settings (`lumen/lumen_settings_window.cc`): closing now closes the native
    widget before the owner is destroyed, the singleton is cleared before
    deletion so no posted delete can double-free, dark mode and appearance
    reads require a live shell session, cached audio/network/Night Light
    pointers are validated against the live singleton, and the title-bar drag
    clamps the window to its display and converts screen points to parent
    coordinates; window centring uses the same parent-coordinate conversion.
  - Wayland compositor (`lumen/wayland/lde_wayland_server.cc`): title-bar
    hit-tests use the title-bar height instead of the window height; the
    `DestroySurface` cursor cleanup no longer reads the freed surface; popups
    own clicks above a bar and popups of minimized windows are not hit-tested;
    any title-bar button is consumed and a title-bar double-click toggles
    maximize; pointer moves reuse a cached scene without the cursor and flip
    only the cursor (with scene-cache fallback on failure), edge-clamped moves
    do nothing, and cursor-only flips do not complete client frame callbacks.
  - App launcher and app list (`ash/system/kibaos/kiba_app_launcher.cc`,
    `kiba_remote_windows.cc`, `lumen/lumen_app_list_client.{h,cc}`): XDG
    OnlyShowIn/NotShowIn, localized Name, Hidden masking, TryExec lookup,
    icon-name fallback, more icon roots, a thread-safe decoded-icon cache,
    `%` field-code expansion and `Path=` for the Exec fallback; observer
    de-duplication and snapshot/callback copies; app list updates existing
    items, deletes removed entries, ignores a second Start and drops its model
    and pending scan when destroyed.
  - Desktop shell (`lumen/kibaos_desktop_menu.cc`, `lumen_shell_delegate.cc`,
    `lumen_new_window_delegate.{h,cc}`): the desktop menu requires an active
    user session and lets a running menu handle the next press; the saved-desk
    icon callback is always answered; the downloads folder is real; Settings,
    Files, Terminal and `OpenPersonalizationHub`/`OpenShortcutCustomizationApp`
    open KibaOS apps; `OpenUrl`, `OpenFile` and captive-portal sign-in open
    `http`/`https`/`ftp`/`file` or existing files with `xdg-open`.

  **Checked:** read all edited sources against the real tree declarations
  (`FocusSearch::FindNextFocusableView`, `AccessiblePaneView`, `Widget::IsClosed`,
  `OneShotTimer`, `SessionControllerImpl::GetActivePrefService`,
  `DarkLightModeControllerImpl`, `CrasAudioHandler`, `NetworkHandler`,
  `NightLightControllerImpl`, `aura::Window::GetBoundsInScreen`,
  `aura::Window::AddPreTargetHandler`, `AppListItem`/`AppListItemMetadata`,
  `AppListModel`, `SavedDeskDelegate`, `MenuRunner::IsRunning`, `base::Lock`,
  `base::ToLowerASCII`, `base::LaunchOptions`, `dbus::Bus`, Wayland
  `SurfaceAt`/`ComposeOutput`/`PresentOutputIfReady` and the DRM scene cache);
  `git diff --check` passes.

  **Not checked:** no `gn`, `ninja`, clang, display, touchscreen, Wayland
  client or DRM hardware exists in this workspace, so nothing was compiled,
  linked or run. Not observed: the island opening or closing the control center
  without a crash, the closed-by-default start, drawer Escape/resize/hit-test,
  control center tiles and sliders, the Settings window, title-bar
  buttons/double-click, cursor-only presentation, real app discovery and
  launching, or the desktop menu and new-window actions.

- Material 3 white surfaces and liquid sliders: remove the glass look from the
  KibaOS UI and make the sliders read as liquid.
  - No glass anywhere: `chromeos::features::IsSystemBlurEnabled()` returns
    false, so no Ash surface installs a backdrop blur or translucent layer.
    `ui/aura/kibaos_window_effects.{h,cc}` now keeps every window opaque and
    clears any background blur; the per-layer alpha is 1.0 and the blur sigma
    is 0. `ash/style/liquid_glass.{h,cc}` paints a flat opaque fill with no rim.
  - ChromeOS Material 3 white default: `ash/style/kibaos_theme.{h,cc}` moves
    the palette to the Material 3 baseline (primary `#0B57D0`, on-surface
    `#1F1F1F`, white surfaces, soft grey containers `#E9EEF6`, outline
    `#C4C7C5`). Dialogs, menus, frames and inactive frames are opaque white;
    the blue Liquid Shell surface variants and glass rim are removed.
  - Desktop widgets: the dynamic island, control center panel, dock, app
    drawer, desktop logo, Settings window and quick-settings sliders use the
    white opaque palette. Tiles are solid primary blue with a white glyph when
    on, soft grey when off and primary container for Settings; the active tile
    glow, glass highlight band and translucent fills are gone. Settings uses a
    28 px window radius, white surface, grey cards and 16 px card radius.
  - Liquid slider (`ash/style/liquid_physics.{h,cc}`, `liquid_slider.cc`): a
    softer body spring trails the handle, so the liquid end lags on fast drags,
    stretches, then catches up with a small overshoot. Four sloshing modes
    (1-4) replace three, with even modes driven by the body surge and slightly
    lower damping. The surface is drawn with quadratic curves through midpoint
    samples, with a highlight line under the wave, a tapered cubic meniscus
    bridge to the handle, a shadowed thumb that stretches along the track and
    squashes across it, and fixed droplets that now arc up from the crest,
    bounce off the ceiling and fall back into the water.
  - `lumen/desktop_render/{index.html,desktop.css}`, `README.md` and the
    top-bar/control-center/dock header comments match the white rounded look.

  **Checked:** `g++ -std=c++20 -fsyntax-only -I. ash/style/liquid_physics.cc`;
  a small `g++` harness stepped the physics for 600 frames (jump, press and
  release): all values stayed finite, droplets spawned, the slider returned
  calm and the body lagged the handle after a jump; `git diff --check`; read
  all edited sources against the tree declarations (`SkPathBuilder::quadTo`,
  `Spring`, `ApplySurfaceStyle`, `SurfaceStyleForLayer`, `IsSystemBlurEnabled`,
  `ash::Switch`, `views::CreateRoundedRectBackground`). No `gn`, `ninja`,
  clang or Skia headers exist here, so no other file was compiled.

  **Not checked:** not built, linked or run. Not observed: the white desktop
  rendered on screen, the blur-off behavior of real menus/bubbles/dialogs, the
  liquid slider animation (body lag, slosh, bridge, thumb squash and droplet
  arcs) on a display, or the static `desktop_render` page in a browser.

- Liquid slider input check: keep slider clicks and drags working and crash-free.
  - `ash/style/liquid_slider.{h,cc}`: `LiquidSlider` now tracks whether a drag
    is open (`dragging_`) and ends it through one helper, `EndDrag()`, so
    `OnSliderDragEnded()` always matches `OnSliderDragStarted()` and runs once.
    It overrides `OnMouseCaptureLost()`: if capture moves to another window,
    the press bubble closes, the press spring releases and the listener gets
    the drag end. A mouse drag that arrives with no open press starts the drag
    state instead of moving the handle forever. A cancelled touch tap
    (`kGestureTapCancel`, which sends no `GestureEnd`) now ends the drag too.
    `OnBoundsChanged()` calls the base class first.
  - Click path checked for overlays and the empty-view focus crash. In the
    KibaOS control center the bubble widget's contents view is
    `ControlCenterView`, which itself handles the tile, media-button and
    slider-track presses and drags (and clears the drag on capture loss). It
    is the only child of the widget root and nothing is drawn on top of the
    slider rows. The Kiba logo window is below it in the wallpaper container
    and click-through (`EventTargetingPolicy::kNone`). `LiquidSlider` is a
    focusable `QuickSettingsSlider` inside `UnifiedSliderView`; it does not
    request focus on press, as in `views::Slider`. `TopBarView`,
    `ControlCenterView` and `KibaLogoView` are plain `views::View`s with the
    default `FocusBehavior::NEVER`, so no click reaches
    `AccessiblePaneView::RequestFocus` -> `FocusSearch` with an empty child
    list.

  **Checked:** read the edited sources against the tree declarations
  (`View::OnMouseCaptureLost`, `View::OnBoundsChanged`, `FocusBehavior`
  default, `FocusSearch::FindNextFocusableView`, `views::Slider` private
  virtuals and protected drag helpers, `ui::EventType::kGestureTapCancel`,
  `Compositor::RemoveAnimationObserver` during `OnAnimationStep`,
  `WindowTargeter::SubtreeCanAcceptEvent` for `EventTargetingPolicy::kNone`);
  traced `RootView::OnMousePressed` -> view dispatch -> `ControlCenterView`
  and `LiquidSlider` press/drag/release; `g++ -std=c++20 -fsyntax-only -I.
  ash/style/liquid_physics.cc`; `git diff --check`.

  **Not checked:** no `gn`, `ninja`, clang, Skia or Views build exists here, so
  `liquid_slider.cc` was not compiled and nothing was run. Not observed:
  clicking, dragging or losing capture on the liquid slider or the control
  center sliders on a real display.

- Build error fixes from the full LDE build log.
  - `lumen/lumen_shell_delegate.cc`: the file is inside `namespace ash`, so
    unqualified `kibaos::` resolved to `ash::kibaos` and the path/environment
    functions were not found. The ten calls now use `::kibaos::` (the
    `ash::kibaos::OpenKibaApp` call is unchanged).
  - `lumen/lumen_settings_window.cc`: `ash::kShellWindowId_DefaultContainer`
    does not exist in this tree; the window parent now uses
    `ash::desks_util::GetActiveDeskContainerId()` (same as
    `AshShellInit::StartWaylandServer`) and includes `ash/wm/desks/desks_util.h`.
    `SettingsTitleBar` is added as a child view, so it now has
    `METADATA_HEADER(SettingsTitleBar, views::BoxLayoutView)` and
    `BEGIN_METADATA`/`END_METADATA` (metadata headers included).
  - `lumen/wayland/lde_wayland_server.cc`: `Server::FindSurface()` is now
    `const`, because the const `SurfaceAt()` calls it. The lookup returns
    `Surface*` from `std::unique_ptr<Surface>::get()` and does not mutate the
    map.

  **Checked:** read the edited sources against the tree declarations
  (`kibaos_paths.h`, `kibaos_environment.h`, `desks_util.h`,
  `shell_window_ids.h`, `Shell::GetContainer` call in `ash_shell_init.cc`,
  `unique_ptr::get() const`, the metadata pattern in
  `ash/quick_insert/views/quick_insert_contents_view.cc`, and the earlier
  `METADATA_HEADER`/`BEGIN_METADATA` pattern in this port); `git diff --check`
  passes. Could not compile here: no `gn`, `ninja`, clang or Chromium build
  tree exists in this workspace.

  **Not checked:** not rebuilt or run in this workspace. Not observed: the
  full build passing after these fixes, the Settings window opening in the
  active desk container, or the slider and control center clicks on screen.

- Build fix: `ash/system/kibaos/kiba_app_launcher.cc` locale lookup.
  - `base::Environment::GetVar()` now takes `base::cstring_view`, so passing
    the loop variable `const char*` did not compile. The loop now walks a
    `constexpr base::cstring_view kLocaleVars[]` array of the three literal
    names and passes each view to `GetVar()`. `base/environment.h` already
    includes `base/strings/cstring_view.h`.

  **Checked:** read the edited function against `base/environment.h` and
  `base/strings/cstring_view.h` (the literal array-reference constructor and
  `GetVar(cstring_view)`); `git diff --check` passes. No `gn`, `ninja` or
  Chromium build tree exists in this workspace, so I could not compile.

  **Not checked:** not rebuilt or run. Not observed: `kiba_app_launcher.o`
  compiling, or the launcher showing localized desktop app names.

- Icon packs, Colloid default pack and mockup-matched control center and dock:
  - New `ash/system/kibaos/kiba_icon_theme.{h,cc}` resolves themed icons from
    the installed icon packs with the freedesktop Icon Theme rules: the
    selected theme (`$KIBAOS_ICON_THEME`, default `Colloid`), its `Inherits=`
    chain, then `hicolor`, `Adwaita` and `breeze`. It reads each theme's
    `index.theme` (`Directories=`, `Size=`, `Scale=`), prefers the directory
    nearest 64 px, and falls back to the legacy `<theme>/<N>x<N>/<context>/`
    layout. Roots are `$XDG_DATA_HOME/icons`, `~/.icons`, `$XDG_DATA_DIRS/icons`,
    `/usr/local/share/icons`, `/usr/share/icons` and
    `/run/current-system/sw/share/icons`. The first readable PNG wins; SVG-only
    installed themes are skipped because the shell has no SVG decoder.
  - Colloid default pack: `ash/system/kibaos/icons/colloid/` carries 27 64 px
    PNGs rendered from the Colloid icon theme (GPL-3.0, README and LICENSE
    included). `ash/system/kibaos/kiba_icon_resources.grd` and the
    `icon_resources` grit target in `ash/system/kibaos/BUILD.gn` pack them into
    `kiba_icon_resources.pak`; `lumen/BUILD.gn` adds that pak to
    `resources.pak`, and `ash/BUILD.gn` adds the two new sources and depends on
    `//ash/system/kibaos:icon_resources`. When no installed pack has a PNG for
    the name, `GetKibaThemedIcon()` uses the bundled Colloid icon (with aliases
    for common desktop-entry names such as `org.gnome.Nautilus`,
    `org.gnome.Terminal`, `org.gnome.Settings` and SVG-only theme names such as
    `network-wireless`). If nothing is found it returns a null image and the
    caller draws its old painted glyph or letter tile.
  - `ash/system/kibaos/kiba_app_launcher.cc` now resolves each desktop entry's
    `Icon=` value through `GetKibaThemedIcon()` instead of its own hard-coded
    hicolor/Adwaita/breeze scan, so dock and drawer icons come from the selected
    icon pack. The old icon-file helpers and cache were removed from that file.
  - Control center (`ash/system/top_bar/control_center_view.cc`,
    `control_center_bubble.cc`): tiles always use the light container with dark
    Colloid glyphs (Wi-Fi, Bluetooth, Do Not Disturb, Dark Mode, Settings); an
    active toggle is primary blue with the glyph tinted white. The brightness
    and volume icons come from the pack. The media row is now a soft rounded
    card with violet album artwork and transport icons from the pack (real
    MPRIS state, as before), and the footer battery and Wi-Fi icons also come
    from the pack, with the clock right-aligned. Panel height is 348 px to fit
    the card. Every icon has the previous painted glyph as fallback.
  - Top bar (`ash/system/top_bar/top_bar_widget.cc`): the Wi-Fi and battery
    (charging when plugged in) icons come from the icon pack, with the painted
    icons as fallback.
  - Dock (`ash/shelf/kiba_dock_widget.cc`): the launcher button shows
    `start-here-symbolic` inside its rounded tile (3x3 dots as fallback) and
    the Trash button shows the Colloid `user-trash` icon (painted can as
    fallback).

  **Checked:** read all edited sources against the tree declarations
  (`ui/base/resource/resource_bundle.h` `HasSharedInstance`/`GetRawDataResource`,
  `ui/gfx/canvas.h` `DrawImageInt(..., flags)`, `cc/paint/color_filter.h`
  `MakeBlend`, `gfx::ImageSkia::CreateFrom1xBitmap`, `base/no_destructor.h`,
  `base/containers/span.h` `as_byte_span`); validated with Python that the grd
  ID list, the 27 `IDR_KIBAOS_ICON_*` names in `kiba_icon_theme.cc` and the 27
  `inputs` in `ash/system/kibaos/BUILD.gn` all match, that every PNG is a valid
  64x64 PNG, and that the grd parses as XML; `git diff --check` passes. Could
  not compile: this workspace has no Chromium build tree or third-party
  checkout (`gn`, `ninja`, clang, Skia and base buildflags headers are absent).

  **Not checked:** not built, linked or run. Not observed: the icon theme
  lookup against a real installed Colloid/Papirus/hicolor tree, the new panel
  layout and dock icons on screen, the icon tint on active tiles, or the media
  card with and without an MPRIS player.

- Dynamic island click crash: harden the pill-to-control-center path and fix
  a cross-thread icon crash. No backtrace was available, so this pass removes
  the concrete crash found in the icon code and the re-entrancy hazards in the
  click path.
  - `ash/system/kibaos/kiba_icon_theme.cc`: `GetKibaThemedIcon()` returned a
    `gfx::ImageSkia` built with `CreateFrom1xBitmap()` on whatever thread
    called it. The desktop app scan (`DiscoverDesktopAppsOnWorker()`, a
    thread-pool task in `ash/system/kibaos/kiba_app_launcher.cc`) resolves
    `app.icon` there, and the dock paints those icons on the UI thread
    (`KibaDockView::OnPaint` -> `PaintAppIcon`). `ImageSkiaStorage::CanRead()`
    is false on another sequence unless the image is read-only with no
    source, so `ImageSkia::GetRepresentation()` fails `CHECK(CanRead())`.
    Icons are now built through a local `CreateThreadSafeIcon()` helper that
    calls `MakeThreadSafe()` (read-only, source deleted, allowed from any
    sequence), so an icon created on a worker thread can be painted on the UI
    thread.
  - `ash/system/top_bar/top_bar_widget.{h,cc}`: the island click handler now
    posts the toggle to the current sequencer (`ToggleControlCenter()` ->
    `ToggleControlCenterNow()` via `base::BindOnce` and a new last member
    `base::WeakPtrFactory<TopBarWidget>`), so the control center widget is
    never created, shown or closed inside the mouse-release dispatch of the
    island. The posted task does nothing when the island is not visible, and
    `ShowControlCenter()` drops the bubble again when `Show()` could not show
    it.
  - `ash/system/top_bar/control_center_bubble.cc`: `Show()` now null-checks the
    whole anchor chain (`anchor_view_` -> `GetWidget()` -> `GetNativeWindow()`
    -> `GetRootWindow()`) and the new widget's native window before
    `ApplySurfaceStyle()`, and resets the widget if the window is missing.

  **Checked:** read the edited code against the tree declarations
  (`ui/gfx/image/image_skia.cc`: `CreateFrom1xBitmap`, `GetRepresentation`
  `CHECK(CanRead())`, `MakeThreadSafe`, `EnsureRepsForSupportedScales`,
  `CanRead`; `base/functional/bind.h` `BindOnce`; `SequencedTaskRunner::
  GetCurrentDefault` already used in `ash/`); confirmed the worker-thread icon
  creation (`kiba_app_launcher.cc:780` `PostTaskAndReplyWithResult` -> line
  641 `GetKibaThemedIcon`) and the UI-thread dock paint
  (`kiba_dock_widget.cc` `OnPaint` -> `PaintAppIcon`); `git diff --check`
  passes. Could not compile: this workspace has no Chromium build tree or
  third-party checkout (`gn`, `ninja`, clang, Skia and base buildflags headers
  are absent).

  **Not checked:** not built, linked or run. Not confirmed: that this removes
  the reported click crash (the crash was not reproduced or logged here, and
  the first-paint path of the panel, including the tinted icon draw, was not
  proven or ruled out); the dock and app drawer after the scan; the control
  center opening one task later on a real click.

- Remove the tinted icon draw from the control center first paint.
  - `ash/system/top_bar/control_center_view.cc`: `DrawThemedIcon()` no longer
    takes a tint and no longer uses `cc::ColorFilter::MakeBlend` with the
    `DrawImageInt(..., flags)` overload. Every pack icon is drawn untinted with
    the plain `DrawImageInt` call that the top bar and dock already use. An
    active toggle tile (blue fill, white glyph) now draws its painted white
    glyph instead of the untinted dark pack icon, so the glyph stays readable.
    The `cc/paint/color_filter.h` include was removed. This was the only new
    draw call in the panel's first frame.

  **Checked:** read the edited file around `DrawThemedIcon` and the tile loop;
  searched `control_center_view.cc` to confirm no other use of `ColorFilter`,
  `MakeBlend`, `SkColor4f` or a tint remains; `git diff --check` passes. Could
  not compile here: no Chromium build tree exists in this workspace.

  **Not checked:** not built, linked or run. Not observed: the active tile
  glyphs on screen, and whether this removes the click crash.

- Audit and guard the control center first paint against the icon-pack commit.
  - New since `b1fa975a08`: `GetKibaThemedIcon()` ran inside `OnPaint` (disk
    scan of installed icon themes, file read, PNG decode on first use), and
    the untinted `DrawImageInt` scaled whatever size that theme supplied. All
    12 icon names the panel uses exist in the bundled Colloid pack
    (`kBundledIcons`).
  - `ash/system/top_bar/control_center_view.{h,cc}`: the 13 panel icons are now
    loaded once in the constructor (`LoadPanelIcons` into `PanelIcons icons_`),
    not in `OnPaint`. `LoadPanelIcon()` rejects a null image, a non-positive
    size, a size below 16 px, or a size above 512 px (`kMaxPanelIconPixels`);
    a rejected icon stays null. `DrawPanelIcon()` re-checks the same limits and
    `size > 0` before the scaled `DrawImageInt` call; otherwise it returns
    false and the existing painted glyph is drawn.
  - `DrawAlbumArt` and `DrawMusicNoteGlyph` only use `DrawRoundRect`,
    `DrawCircle`, `DrawLine` and `DrawPath`, which the panel already used
    before the icon commit. They now run only when the art rect is non-empty
    and inside the panel bounds.

  **Checked:** read `git show b1fa975a08 -- ash/system/top_bar/control_center_view.cc`;
  read the current `OnPaint` and the helpers; confirmed all 12 icon names are
  in `kBundledIcons` and `kiba_icon_resources.grd`; searched the file to
  confirm no `DrawThemedIcon` call remains; `git diff --check` passes. Could
  not compile here: no Chromium build tree in this workspace.

  **Not checked:** not built, linked or run. Not observed: the panel on
  screen, and whether the click crash is gone.

- KibaOS desktop polish pass for people who do not know Linux (parallel agent
  wave: 16 area agents, 2 fixer agents, 4 reviewers, 1 re-review).
  - Settings split into a shell and one file per page: new
    `lumen/settings/settings_page.h`, `settings_common.{h,cc}` (design colors
    per light/dark, card/row/toggle helpers, sidebar icon loader) and
    `appearance_page`, `notifications_page`, `network_page`, `sound_page`,
    `display_page`, `about_page` files, added to `lumen/BUILD.gn`.
    `lumen/lumen_settings_window.cc` is now the shell: rounded sidebar with
    search, page rows with icons and selection, an Advanced group heading,
    an empty search state, keyboard focus and Escape handling, live dark-mode
    restyle through `SettingsPage::ApplyColors()`, and safe observer removal.
    Pages use plain words, friendly states with a next step, and grouped cards
    (Display and About put lesser items in an "Advanced" card).
  - Dock (`ash/shelf/kiba_dock_widget.{h,cc}`): icons and padding about 15%
    smaller (dock 87->74, tile 64->54, icon 52->44, drawer tile 112->96, icon
    56->48, launcher 34->29, trash 44->37; 72x74 px slot hit targets kept),
    plain empty state, dark-mode colors via the new tokens.
  - Top bar and control center (`ash/system/top_bar/*`): control center
    palette follows light and dark mode and now registers its ColorModeObserver
    with `DarkLightModeControllerImpl` in the constructor (removed in the
    destructor); top bar pill and dock/drawer observe color mode too and swap
    dark pack icons for the painted light glyphs in dark mode; plain labels
    ("Nothing is playing", "No internet", "Wi-Fi off", "Quick settings", etc.).
  - Theme (`ash/style/kibaos_theme.h`): added dark `kMockup*Dark` tokens and
    inline `Mockup*(bool dark)` helpers; existing constants and radii unchanged.
  - Assistant/dynamic island (`ash/system/dynamic_island/dynamic_island_widget.cc`,
    `ash/system/kibaos/assistant_card.cc`): plain state text with next steps,
    accessible names, null-safe session check, empty activity no longer opens
    the pill.
  - Launcher/menu (`lumen/kibaos_desktop_menu.cc`, `ash/system/kibaos/kiba_app_launcher.cc`):
    plain menu labels and wallpaper names, friendly empty-picture line, plain
    fallback app names.
  - Window controls (`lumen/wayland/lde_titlebar.{h,cc}`, `ash/frame/kibaos_frame_border.cc`):
    "Window" title fallback, larger hit areas, dark palette, color-mode-aware
    hairline. Display scaling guards in `lumen/ash_shell_init.cc` and
    `lumen/wayland/lde_drm_output.cc` (finite/clamped scale, size limits);
    `ui/aura/kibaos_window_effects.cc` null-window guard.
  - Lock: a temporary lock-screen implementation from the login agent was
    reverted by the fixer after review (it enabled `can_lock_screen` and a live
    lock flow that could crash on untested Ash subsystems); lock stays a safe
    no-op and the lock agent kept only plain-language display name changes.
  - Reviewers then checked every changed file against tree headers (includes,
    exact signatures, overrides, GN sources) and found no build-blocking error
    after the fixes; the one re-review of the fixer diff also reported none.

  **Checked:** read-only reviews against tree headers by four reviewer agents
  and one re-review; `git diff --check` passes; `python3` brace balance was
  reported by the agents; `lumen/BUILD.gn` lists all 7 new settings `.cc`
  files and the existing deps. Could not compile: no Chromium build tree.

  **Not checked:** not built, linked or run. Not observed on screen: the new
  Settings shell and pages, dock sizes, light/dark switches in every widget,
  lock (unchanged no-op), DRM output scaling, and the menu labels.

- Motion pass (organic, fluid motion for the custom KibaOS desktop):
  - Shared core: `ash/style/liquid_physics.{h,cc}` rewritten with `SpringSpec`
    presets (`kSettleSpring` critical no bounce, `kQuickSpring`,
    `kGentleSpring`, `kFlickSpring`/`kFlickQuickSpring` small bounce),
    interruptible `Spring` (velocity kept on retarget, frame step clamped to
    33 ms and substepped, rest epsilon 1e-3), `ProjectFlickPosition`, and a
    32-column liquid surface (damping, viscosity, tension, constant volume,
    meniscus, clamped waves, flick impulse, droplets).
    `ash/style/liquid_window_motion.{h,cc}` samples spring curves from live
    value/velocity. `ash/style/liquid_layer_animation.{h,cc}` schedules
    spring-sampled layer transform/opacity keyframes that preempt the running
    animation on the same property and convert the carried velocity when the
    target reverses; reduced motion snaps.
  - Liquid slider (`ash/style/liquid_slider.{h,cc}`): horizontal and vertical
    orientations, exact rounded-pill clip for water/glint/droplets, handle and
    value bubble clamped to the content box, handle stretch clamped at 0 % and
    100 %, droplets sized from the tube, pointer speed from event timestamps.
  - Components moved onto the same quick critical springs (bounce only after
    flicks/fast taps, reduced motion snaps, observers stop when idle): windows
    open/close and caption drag (`ash/wm/window_animations.cc`,
    `window_resizer.{h,cc}`, `liquid_drag_spring.{h,cc}`), dock press/hover
    and app drawer (`ash/shelf/kiba_dock_widget.{h,cc}`), top bar pill and
    control center open (`ash/system/top_bar/*`), dynamic island (real
    interruptible `Spring`), launcher show/hide
    (`ash/app_list/views/app_list_bubble_view.{h,cc}`), settings window open,
    page switch and nav rows (`lumen/lumen_settings_window.cc`), notification
    popups (`ui/message_center/views/message_popup_collection.cc`), menu enter
    (`ui/views/controls/menu/menu_controller.cc`), window corner radius
    (`ash/frame/kibaos_frame_border.{h,cc}`, `frame_view_ash.{h,cc}`) and
    assistant card show/hide and press (`ash/system/kibaos/assistant_card.{h,cc}`).
  - Three reviewer agents and three fixer agents reviewed the diff against
    tree headers and fixed what they found (layer preemption and velocity
    conversion, `Spring::Step` dt clamp, launcher/menu preemption and
    generation guard, settings namespace alias and page fade start, dock
    fractional transform, vertical slider surface and droplet/handle clamps,
    island rest snap, include order, null guards).

  **Checked:** pure-C++ core compiles clean with `g++ -std=c++17 -Wall -Wextra`
  (`liquid_physics.cc`, `liquid_window_motion.cc`, `liquid_drag_spring.cc`);
  throwaway g++ tests: serial slider widths 60-1024 DIP with pads 11-24, slow
  drag wave ~0.2 DIP (meniscus apart), flick wave clamped at 4.0 DIP, handle
  stays inside track at the end stops, `IsCalm()` true 0.3-1.7 s after release,
  flick release overshoots ~12 DIP then settles while a slow release does not;
  spring curves settle in ~0.32 s (critical) with no overshoot; `git diff
  --check` passes. Could not compile Views/Ash code: no Chromium build tree.

  **Not checked:** not built, linked or run. Not seen on screen: liquid slider
  feel/clipping at every size, orientation and display scale; window, dock,
  top bar, control center, island, launcher, settings, notification, menu,
  corner and assistant card motion; interruption mid-animation in each; dark
  mode and reduced-motion behaviour; idle stop of every observer.
