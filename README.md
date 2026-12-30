# LumenDE (LDE) / KibaDE

LumenDE (LDE), also called KibaDE, is the KibaOS desktop environment in this repository. It is an experimental fork of Chromium and ChromiumOS. It keeps the Ash window manager, the Aura windowing library, Views and the Chromium compositor, and removes the browser around them. `chrome/` is gone. The desktop is one process and one executable, and the file keeps the name `chrome`.

LDE is Wayland native. It is a Wayland client, and it is also its own Wayland server. With `--lde-drm` it owns the DRM/KMS output and the seat input directly, so the session needs no Weston, labwc or other compositor.

## Names

| Name | Meaning |
| --- | --- |
| LumenDE, LDE | The desktop environment this repo builds |
| KibaDE | Another name for LDE |
| KibaOS | The operating system around LDE |
| `chrome` | The executable file name that the KibaOS session and packaging expect |
| `//lumen:lde` | The GN target of the desktop |

## Repository layout

```
LDE (this repo)
├── ash/          Ash window manager (shell, shelf, system UI)
├── ui/aura/      Aura windowing library
├── ui/views/     Views widget toolkit
├── lumen/        LDE entry point, shell delegate, glue and Wayland server
│   └── wayland/  LDE's Wayland server, DRM/KMS output, seat input, dmabuf
├── lde/          PLAN.md: scope, phases and the pass log
├── chromeos/     ChromeOS platform components (rebranded as KibaOS)
├── components/   Platform layer kept for the shell (viz, prefs, metrics, ...)
└── tools/lumen/  Build and check helpers
```

`lde/PLAN.md` is the scope document and the append-only pass log. Each pass records what was **Checked** and what was **Not checked**.

## What the desktop is

- **Shell.** `lumen/main.cc` starts `AshShellInit`, which brings up the platform pieces Ash needs and then creates `ash::Shell` directly. There is no browser process and no separate GPU process.
- **Shell delegate.** `LumenShellDelegate` implements `ash::ShellDelegate` and covers the Ash sub-delegates (capture mode, clipboard, coral, game dashboard, accessibility, nearby share, saved desks, tasks, focus mode, system sounds and others). KibaOS glue lives in `lumen/kibaos_*.{h,cc}`: environment, paths, prefs, shell glue, the Gummi assistant card, and desktop widgets.
- **Compositor.** `LumenContextFactory` owns the frame-sink managers and the in-process `ui::ContextFactory`, and `LumenKeyboardUIFactory` makes the virtual keyboard window. The display compositor, command buffer and raster context are compiled as product code in `//lumen:lde_in_process_compositor`, so no target is test-only.
- **Liquid Shell (KibaOS look).** `ash::features::kLiquidShell` is enabled by default. The desktop paints the KibaOS look: a blue landscape wallpaper bundled next to the binary (`default-wallpaper.png`, used when the session passes no `--default-wallpaper-large`), a centered circular KibaOS logo, a floating top-center dynamic island with clock/Wi-Fi/battery, an open centered white rounded Quick Settings panel (five tiles, brightness and volume sliders, Dreamscape media row, battery/network/date footer), and a floating bottom-center white dock (launcher, app icons, separator, Trash, per-app running and active dots). Dock icons focus or minimize open windows (LDE's own Aura windows, socket-mode Wayland windows shown through Aura, and external client windows in `--lde-drm` mode through the compositor's window list) and start the matching desktop apps (KibaOS Files, Firefox/Helium, Discord, Terminal, Spotify, Steam; Trash opens the trash folder) only when no window exists; the launcher opens the app list. The Wi-Fi, Bluetooth, Do Not Disturb and Dark Mode tiles show and change system state. The Quick Settings brightness and volume sliders follow real platform state and write changes; the island battery fill, footer battery percent and footer network label follow `PowerStatus` and `NetworkStateHandler`. The Quick Settings Settings tile and desktop menu open Lumen's native Views Settings window (appearance, notifications, Wi-Fi, volume/mute, displays, Night Light, mirroring, and About), with an external settings app as fallback. Right-clicking the wallpaper opens a native desktop menu (terminal, settings, lock screen, wallpaper selection). The stock taskbar/nav/status/hotseat UI is hidden in a user session. Sliders keep the existing LiquidShell look, spring window animations, restyled frames and launcher, RTL and multi-display support.
- **Resources.** The shell reads three paks next to the binary: `chrome_100_percent.pak`, `locales/en-US.pak` and `resources.pak`. `resources.pak` also carries two empty Files window slots that the KibaOS packaging fills (`lumen/resources/files_page_slots.grd`). The paks stay in the Chromium `.pak` format.
- **ICU.** The ICU data tables are linked into the binary (`lumen/tools/gen_icu_data_asm.py`, `lumen/icu_data.{h,cc}`), so the session needs no `icudtl.dat`. A build without the data file links an empty blob and falls back to loading the file.
- **Target names.** The executable target is `//lumen:lde`, `output_name = "chrome"`. `group("chrome")` keeps `//lumen:chrome` and `ninja chrome` working.

## What is not in LDE

- No browser, no tabs, no Blink renderer, no `content/` layer.
- No JavaScript engine: V8, `gin` and all `//v8` and `//gin` labels are gone. PDF has no scripting and no XFA forms. The proxy resolver has no PAC (proxy auto-config) script support; system proxy settings still work.
- No TypeScript, WebUI pages or JavaScript mojom bindings. The mojom TS, JS and Fuzzilli generators are gone.
- No Web Apps, sync, policy, autofill, history, bookmarks or sign-in layers.
- No headless embedder (`headless/`), no sample WebUI app, no remoting native messaging hosts.
- Still present, because the shell links them: Ash, Aura, Views, `cc`, Skia, `ui/gfx`, `viz`, prefs, metrics, and the platform layer in `components/`.

## Wayland

LDE is one binary with two Wayland roles, selected by switches.

### Client

The Ozone Wayland platform (`ui/ozone/platform/wayland`) builds for ChromeOS under the GN arg `lde_ozone_platform_wayland`, which defaults to `true`. With it, `ozone_platform` is `"wayland"` unless the command line says `--ozone-platform=x11` or `=drm`. The x11 and drm platforms are still built. A ChromeOS build needs the Wayland sources from DEPS (`third_party/wayland/src`, `third_party/wayland-protocols/src`); `tools/lumen/fast_build.sh` warns when they are missing.

### Server

`lumen/wayland/lde_wayland_server.{h,cc}` owns a `wl_display` on its own thread. It publishes these globals:

- `wl_compositor` v4 and `wl_subcompositor`
- `wl_shm`
- `wl_output` v2
- `wl_seat` v3 (pointer, keyboard and touch; client pointer cursors)
- `wl_data_device_manager` v3 (clipboard and primary selection, drag-and-drop)
- `xdg_wm_base` v3 and `zxdg_decoration_manager_v1`
- `zwp_linux_dmabuf_v1` v3 (ARGB8888 and XRGB8888, linear modifier only)

It listens on a socket in `XDG_RUNTIME_DIR` and prints the socket name. `--lde-wayland-socket=NAME` picks the name; an empty value asks libwayland for the next free name.

Two modes:

- **`--lde-wayland-server`** starts the server after `ash::Shell` exists. Client toplevels appear as Aura windows on the active desk, drawn with `views::ImageView` (`lumen/wayland/lde_wayland_windows.{h,cc}`). LDE is still the Wayland client of the session that started it.
- **`--lde-drm`** makes LDE own the machine. The server starts before Ozone, opens the DRM/KMS output, takes seat input and publishes its socket. `WAYLAND_DISPLAY` is set to that socket, so LDE's own UI (Ozone Wayland) is its first client. `--lde-drm-device=PATH` picks the card node; the default tries `/dev/dri/card0`, `card1` and so on. When neither `--use-gl` nor `--use-angle` is given, GL defaults to ANGLE SwiftShader so LDE presents through `wl_shm`.

### DRM/KMS output

`lumen/wayland/lde_drm_output.{h,cc}` opens `/dev/dri/card*`, drives every connected connector that has a usable mode and a free CRTC, creates two dumb buffers per output, sets DRM master, sets each CRTC once and then flips pages per output with page-flip events. Outputs are laid out left to right on one desktop; `drmHandleEvent` handles the flip completions and the server publishes one `wl_output` global per output.

### Seat input

`lumen/wayland/lde_input.{h,cc}` reads `/dev/input/event*` devices, classifies keyboards, relative mice, touchpads and touchscreens, grabs them, and parses EV_REL, EV_ABS, EV_KEY and SYN_REPORT into pointer motion, buttons, wheel moves, touch contacts and key events. Each device has its own keyboard or pointer role; a device that disappears is closed and its capabilities are recomputed; `SYN_DROPPED` resets the partial event state; hi-res wheel events are used instead of the low-res pair when present. A touchpad moves the pointer with one finger, scrolls with two fingers, forwards clickpad buttons, and ignores `BTN_TOUCH`/`BTN_TOOL_*`. A touchscreen reports tracked touch contacts; the server sends them to the focused client through `wl_touch` and maps a touch to a left click for a client without touch support or a server-drawn title bar. Each touchscreen maps to the output named by its udev `WL_OUTPUT` property, read from `/run/udev/data/c13:<minor>`: the value is a DRM connector name such as `HDMI-A-1`, `eDP-1` or `DSI-1`, or the server output name such as `LDE-2`. Without a matching property the touchscreen maps to the first output. A rule such as `SUBSYSTEM=="input", KERNEL=="event*", ATTRS{name}=="...", ENV{WL_OUTPUT}="HDMI-A-1"` sets the property. In DRM mode the server sends input to the focused `wl_pointer`, `wl_keyboard` and `wl_touch`, and composes the client's `wl_pointer.set_cursor`   image at its hot spot when one is set (a null cursor surface hides the pointer; the built-in cursor is the fallback when no cursor is set, the image is unusable or the surface is destroyed). A drag-and-drop session runs through `wl_data_device` in DRM mode: the client's drag icon is drawn at the pointer plus its attach offset, the surface under the pointer receives offers and enter/motion/leave/drop, and Escape, a release outside an accepting target, or loss of the source, origin, icon or target cancels the drag. Keyboard keymaps are built with xkbcommon, sent through a memfd, and the same keymap state produces the modifier masks sent with key events (built-in masks when `USE_XKBCOMMON` is off or no keymap exists; a failed keymap send falls back to `NO_KEYMAP`).

### Window management and desktop controls

In DRM mode the compositor keeps the desktop state itself:

- Each output is a `wl_output` global at its desktop origin; surfaces span the desktop and receive `wl_surface.enter`/`leave` for the outputs they cover. A full-output toplevel of the desktop client can be the background of each output (LDE's own Ash UI); other windows stack above it and open on the output under the pointer, clamped inside the desktop. A new window gets keyboard focus; a click focuses and raises its window. In socket mode a toplevel's `app_id` and title reach its Aura window (`kAppIDKey`, `kShelfIDKey` and window title), so the dock matches open socket-mode Wayland windows to their apps. In DRM mode the compositor keeps a minimized state for each toplevel, leaves minimized windows out of composition, hit-testing, focus and window cycling, and sends the external window list (id, app id, title, active, minimized, stacking order) to the dock through a UI-thread callback. Dock clicks send focus or minimize commands for a window id back to the server thread through an eventfd wakeup.
- `xdg_toplevel` supports maximize/unmaximize, fullscreen/unfullscreen (including a requested `wl_output`), tile left/right (half output), `move` and `resize` by pointer grab, and saves/restores the pre-maximized geometry. Configures carry activated, maximized, fullscreen and tiled states (version-gated). The initial configure is sent after the first `xdg_surface` commit, as xdg-shell requires.
- In DRM mode the server draws a 28 px title bar with a title and close/maximize buttons above each decorated toplevel (`lumen/wayland/lde_titlebar.{h,cc}`): dragging the bar moves the window, the buttons close or maximize/restore it. `zxdg_decoration_manager_v1` is published: DRM mode defaults to server-side decorations unless the client asks for client-side, and socket-only mode answers client-side.
- The clipboard is implemented in `lumen/wayland/lde_clipboard.{h,cc}`: `wl_data_device_manager` v3 plus `wl_data_source`, `wl_data_device` and `wl_data_offer`. A client's `set_selection` becomes the selection owner; the focused client receives an offer for the selection, and `receive` forwards a pipe fd through `wl_data_source.send`. `start_drag` starts a drag through compositor hooks: the origin and icon surfaces are validated, the icon gets the drag-icon role, `accept`/`set_actions`/`receive`/`finish` negotiate the target side, and source events report target/action/drop/finish or cancel. Dropping on an accepting target sends `drop`, `dnd_drop_performed` and `dnd_finished`; a release outside a target, Escape, or a destroyed source, origin, icon, target or offer sends `cancelled`. The icon surface is drawn at the pointer with its `wl_surface.attach` offset and never becomes a window.
- `wl_subsurface` implements position, stacking relative to siblings, sync/desync and destroy; subsurfaces compose after their parent, with a parent that is itself a subsurface rejected. Subsurface and popup windows have a depth limit.
- `xdg_popup` reads its positioner (size, anchor rect, offset), maps relative to its parent, takes a grab and sends `popup_done` on an outside click or Esc; `reposition` updates the position and answers with `repositioned` and new configures, and destroying the parent dismisses its popups.
- `wl_surface.set_buffer_scale` scales a buffer by an integer factor when composed, with clipped nearest-neighbour blitting. Surfaces unmap on an attach with no buffer, or when the client destroys its xdg role.
- Frame callbacks wait for the page-flip completion in DRM mode, so a client is not answered before its frame is shown.

Keyboard shortcuts in DRM mode: **Alt+Tab** / **Alt+Shift+Tab** cycle and raise windows, **Alt+F4** and **Super+Q** ask the focused window to close, **Super+Up** / **Super+Down** maximize and restore, **Super+Left** / **Super+Right** tile, **Super+F** toggles fullscreen, and **Super+Tab** also cycles. **Alt+Left drag** moves a window and **Alt+Right drag** resizes it.

### Composition and dmabuf

In DRM mode the server composes committed client surfaces into each output's scanned-out frame on the CPU: windows are placed on the desktop, each output draws only what intersects it, server-drawn title bars are painted above their clients, the rest is in map order with popups and subsurfaces above their parents, and a software cursor is drawn on the output under the pointer.

`lumen/wayland/lde_dmabuf.{h,cc}` imports linear dmabufs so GL clients show content: it duplicates the plane fd, accepts single-plane linear (or invalid-modifier) ARGB8888/XRGB8888 images up to 16384 per side and 256 MiB, maps plane 0 for CPU reads, brackets the copy with `DMA_BUF_IOCTL_SYNC`, copies rows into the BGRA32 frame and unmaps and closes the fds. The buffer is released at attach time, the same as `wl_shm`.

### Limits

- Software composition only; no direct scanout.
- Single-plane, linear ARGB8888/XRGB8888 dmabufs only. Tiled, multi-plane, YUV or non-mappable buffers are rejected with a log reason and a `failed` event; the client gets a released empty buffer.
- No dmabuf v4 feedback, no explicit sync fences.
- Relative mice, touchpads, touchscreens and keyboards; no tablet or absolute pointer protocol, no tap-to-click, touchpad gestures or pointer acceleration.
- Clipboard and primary-selection copy-and-paste work through `wl_data_device`; drag-and-drop works in DRM mode with the server pointer, but socket-only mode cancels `start_drag` (it has no server seat input), and touch-initiated drags are not handled. Client pointer cursors are copied from `wl_shm` or linear dmabuf surfaces; a cursor surface with an unsupported buffer falls back to the server cursor.
- Server-side title bars draw with a built-in 5x7 ASCII font; non-ASCII titles show `?`. There is no window menu and no edge resize grip outside the client or title bar buttons (Alt+drag and client `xdg_toplevel.resize` still resize).
- Outputs are laid out left to right in discovery order; no output configuration or VT switch or session restore. A touchscreen needs a udev `WL_OUTPUT` rule to map to a non-first output; otherwise it uses the first output.
- In `--lde-drm` mode, wl_shm and dmabuf client frames are composed on the CPU; the server needs read/write access to `/dev/dri/card*`, DRM master, read access to `/dev/input/event*` and xkb-data.

## Build

LDE builds only for `is_chromeos`. There is no `gn`, `ninja` or clang toolchain in every development workspace; the KibaOS build machine runs the real build.

```
tools/lumen/fast_build.sh          # configure (when needed) and build out/fast/chrome
tools/lumen/fast_build.sh --check  # syntax-check changed files in parallel
```

`fast_build.sh` writes fast GN args (`clang_use_chrome_plugins = false`, `init_stack_vars = false`, `enable_precompiled_headers = false`, `use_alloc_token = false`, `enable_ubsan_hardening = false`, `optimize_for_fuzzing = true`, `use_icf = false`), rewrites `args.gn` only when it changes, skips `gn gen` when `build.ninja` and `compile_commands.json` exist, and refreshes `compile_commands.json` when `build.ninja` is newer.

Other helpers in `tools/lumen/`:

- `testonly_sweep.py` parses BUILD.gn files and walks the `//lumen:lde` closure for production-to-test-only edges.
- `v8_sweep.py` follows `import()` from the build files and checks for `//v8` references.
- `v8_args_sweep.py` checks for `v8_*` arguments that no loaded file defines.
- `compile_command.py` builds one compile command from `compile_commands.json`.

## Run

```
out/fast/chrome                    # start the shell
out/fast/chrome --lde-drm          # LDE owns DRM/KMS output and seat input
out/fast/chrome --lde-drm --lde-drm-device=/dev/dri/card0
out/fast/chrome --lde-wayland-server   # socket-only Wayland server, other apps join
```

In session use, LDE is started with `--lde-drm --ozone-platform=wayland`. The KibaOS session wrapper is outside this repository (`chromiumos-ash-session.sh` in the KibaOS packaging repo); it runs the session child with those two flags and disables Xwayland. It should check that `/dev/dri/card*` is readable and writable before it starts LDE. `KIBAOS_LDE_DRM_DEVICE` and `KIBAOS_LDE_WAYLAND_SOCKET` can pass the two optional switch values. With software GL, add `--use-gl=angle --use-angle=swiftshader`.

Other apps join the desktop by using the printed `WAYLAND_DISPLAY` socket.

## Verification status

Many passes in this repo were checked with static scans, Python syntax checks, XML or JSON parses, `git diff --check`, and `g++ -std=c++23 -fsyntax-only` against local stub headers. A full `gn gen`, compile, link and run is done by the KibaOS build and image. Each pass in `lde/PLAN.md` states exactly what was checked and what was not, including the runtime risks that were not observed.

## License

KibaOS, LumenDE (LDE) and KibaDE are derived from Chromium and ChromiumOS and retain their BSD-style license. See `LICENSE` and `LICENSE.chromium_os`.
