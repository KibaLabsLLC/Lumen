#!/usr/bin/env bash
# Fast local Lumen build for a small machine (4 cores / 16 GB).
#
# A from-scratch Chromium-family build cannot be instant; what this script
# does is make each round of the edit/fail loop short:
#
#   * a compiler cache (sccache, falling back to ccache) keeps every object
#     that is compiled again identical - a fresh output directory or a
#     rebuild after `git checkout` then costs almost nothing;
#   * is_component_build links many small shared libraries instead of one
#     chrome binary, so an incremental build relinks a .so instead of chrome;
#   * symbol_level / blink_symbol_level / v8_symbol_level = 0 remove the debug
#     info, which is roughly half of the compile time and most of the link
#     time (no source-level debugging in this build - use a second output
#     directory with default symbols if you need a debugger);
#   * -k 0 keeps going after a compile error, so one run reports every broken
#     file instead of failing again on the next one an hour later.
#
# Usage:
#   tools/lumen/fast_build.sh                  # configure + build chrome
#   tools/lumen/fast_build.sh chrome media     # configure + build these targets
#   tools/lumen/fast_build.sh obj/ui/gfx/gfx/harfbuzz_font_skia.o
#                                            # build one object (the path printed
#                                            # in a FAILED: line) - seconds
#   OUT_DIR=out/dbg tools/lumen/fast_build.sh   # a second, differently named tree
#
# Run it from the checkout root, with depot_tools on PATH for gn/autoninja.
set -euo pipefail

cd "$(dirname "$0")/../.."

out=${OUT_DIR:-out/fast}
targets=("$@")
if [ ${#targets[@]} -eq 0 ]; then
  targets=(chrome)
fi

if [ ! -f build/config/BUILDCONFIG.gn ]; then
  echo "fast_build: run this from a Chromium checkout (no build/config found)" >&2
  exit 1
fi

# cc_wrapper is the hook build/toolchain/cc_wrapper.gni provides; this tree
# builds with ninja (no siso), so a wrapper actually caches every object.
wrapper=""
for candidate in sccache ccache; do
  if command -v "$candidate" >/dev/null 2>&1; then
    wrapper=$candidate
    break
  fi
done

if [ -n "$wrapper" ]; then
  if [ "$wrapper" = ccache ]; then
    # Object paths are absolute and differ per output directory otherwise.
    export CCACHE_BASEDIR="${CCACHE_BASEDIR:-$(pwd)}"
    export CCACHE_SLOPPINESS="${CCACHE_SLOPPINESS:-include_file_mtime,time_macros}"
    export CCACHE_MAXSIZE="${CCACHE_MAXSIZE:-20G}"
  fi
  export SCCACHE_DIR="${SCCACHE_DIR:-$PWD/.sccache}"
  export SCCACHE_CACHE_SIZE="${SCCACHE_CACHE_SIZE:-20G}"
fi

mkdir -p "$out"
cat > "$out/args.gn" <<EOF
# Written by tools/lumen/fast_build.sh - edit the script, not this file, or
# your next run overwrites it. Keep a hand-tuned output directory if you need
# symbols, is_official_build or a non-ChromeOS target (see "Smaller builds").
target_os = "chromeos"
target_cpu = "x64"

is_debug = false
is_official_build = false
is_component_build = true
dcheck_always_on = false
treat_warnings_as_errors = false
enable_nacl = false
chrome_pgo_phase = 0

# Compile and link faster: no debug info, no thin LTO in this configuration.
symbol_level = 0
blink_symbol_level = 0
v8_symbol_level = 0
use_thin_lto = false
EOF

if [ -n "$wrapper" ]; then
  echo "cc_wrapper = \"$wrapper\"" >> "$out/args.gn"
else
  echo "fast_build: no sccache or ccache on PATH - builds will not be cached." >&2
  echo "fast_build: 'apt install ccache' or 'cargo install sccache' helps most." >&2
fi

# gn re-reads every BUILD.gn on any change; --fail-on-unused-args catches an
# arg this checkout no longer has instead of silently ignoring it.
gn gen "$out" --fail-on-unused-args

# autoninja picks -j for this machine; keep it if depot_tools is missing.
ninja_bin=autoninja
if ! command -v autoninja >/dev/null 2>&1; then
  ninja_bin=ninja
fi

echo "fast_build: $ninja_bin -C $out -k 0 ${targets[*]}"
NINJA_STATUS="${NINJA_STATUS:-[%f/%t %es] }" \
  "$ninja_bin" -C "$out" -k 0 "${targets[@]}"
