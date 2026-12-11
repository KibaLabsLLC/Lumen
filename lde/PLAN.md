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
| L1 | Wayland client: build `ui/ozone/platform/wayland` for `is_chromeos` and let LDE run with `--ozone-platform=wayland` | Medium | Needs `ozone_platform_wayland = true` and the `is_linux` gate lifted in `ui/ozone/BUILD.gn`. LDE is then a Wayland app under another compositor — useful for testing, not yet a desktop. |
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
- **L1 not started, and it cannot be guessed.** `ui/ozone/platform/wayland/BUILD.gn`
  starts with `assert(is_linux)`, and `build/config/BUILDCONFIG.gn:338` sets
  `is_linux = current_os == "linux"`, so a `target_os = "chromeos"` build never
  compiles the Wayland platform. Lifting that means changing the assert, the
  `is_linux` gate in `ui/ozone/BUILD.gn:59`, and the Linux-only parts of the
  platform (GTK, `//ui/linux`, libwayland-client from `pkg_config`). That needs
  a build to land, and this workspace has no `gn`, `ninja` or `clang`.
- `lde/PLAN.md` is the only file in `lde/` so far. The code lives in `lumen/`
  until a phase moves a whole area.
