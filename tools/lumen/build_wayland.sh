#!/usr/bin/env bash
# Build LDE with the Wayland Ozone platform turned on, in one command.
#
# LDE normally builds for the ChromeOS target with the x11 and drm Ozone
# platforms only, because the Wayland platform is a Linux desktop
# implementation. The GN arg `lde_ozone_platform_wayland`
# (build/config/ozone.gni) compiles it for the ChromeOS target as well, so LDE
# can run as a Wayland client.
#
# This script writes to its own output directory (out/wayland by default), so
# the ordinary build in out/fast or out/Ash keeps the args it already has. The
# defaults of args.gn are not copied here: they come from fast_build.sh, which
# this script calls, and the one extra arg goes in through GN_ARGS_EXTRA.
#
# Usage:
#   tools/lumen/build_wayland.sh              # configure out/wayland + build chrome
#   tools/lumen/build_wayland.sh lde          # build a named target instead
#   tools/lumen/build_wayland.sh --check ui/ozone/platform/wayland/ozone_platform_wayland.cc
#                                            # syntax-check a file in that tree
#   OUT_DIR=out/wl tools/lumen/build_wayland.sh
#                                            # a different output directory
#
# Then start LDE inside a Wayland session:
#
#   WAYLAND_DISPLAY=wayland-0 out/wayland/chrome --ozone-platform=wayland
#
# A machine without a Wayland compositor cannot run it; the build still works.
# Run this from the checkout root, with depot_tools on PATH for gn/autoninja.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
cd "$here/../.."

out=${OUT_DIR:-out/wayland}

if [ ! -f build/config/BUILDCONFIG.gn ]; then
  echo "build_wayland: run this from a Chromium checkout (no build/config found)" >&2
  exit 1
fi

if ! command -v gn >/dev/null 2>&1; then
  echo "build_wayland: gn is not on PATH; put depot_tools on PATH first." >&2
  exit 1
fi

# The platform needs the Wayland libraries and the protocols. They come from
# third_party/wayland/src and third_party/wayland-protocols/src, which DEPS
# fetches, so a checkout that was never synced fails here with a missing
# source path, not with a compiler error.
if [ ! -d third_party/wayland/src/src ]; then
  echo "build_wayland: third_party/wayland/src is empty; run 'gclient sync'." >&2
  exit 1
fi

targets=("$@")
if [ ${#targets[@]} -eq 0 ]; then
  targets=(chrome)
fi

# fast_build.sh writes args.gn for the output directory and does the build. The
# extra line is added on top of its defaults; a plain fast_build.sh run has no
# GN_ARGS_EXTRA and writes the args it always wrote.
export OUT_DIR="$out"
export GN_ARGS_EXTRA=${GN_ARGS_EXTRA:-"lde_ozone_platform_wayland = true"}

echo "build_wayland: LDE with lde_ozone_platform_wayland=true in $out"
exec "$here/fast_build.sh" "${targets[@]}"
