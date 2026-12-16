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
#   * clang_use_chrome_plugins = false skips the clang source-checking plugins,
#     init_stack_vars = false removes the per-file stack initialisation,
#     enable_precompiled_headers = false keeps pch off,
#     enable_ubsan_hardening = false skips the array-bounds/return traps, and
#     optimize_for_fuzzing = true selects -O1 instead of ChromeOS's default
#     -Os; all of these cut compile time (-O1 trades some run-time speed);
#   * use_icf = false skips identical-code folding, which makes links faster;
#   * unmodified args.gn and build.ninja skip gn gen, so a normal edit/build
#     loop does not regenerate the build files on every run;
#   * use_siso = true when siso is on PATH. siso is Chromium's primary build
#     tool (default for non-Google environments since 2025): it avoids most
#     stat and disk I/O, shares one address space across the actions it runs,
#     and is a drop-in for ninja, which matters most exactly on a 4-core box.
#     siso also runs actions on a REAPI backend if you set use_remoteexec and
#     have one - that is the single biggest lever there is, and the only one
#     that removes work from this machine instead of making it cheaper.
#   * -k 0 keeps going after a compile error, so one run reports every broken
#     file instead of failing again on the next one an hour later;
#   * --check compiles a single file with -fsyntax-only and the exact flags
#     ninja would use, so a fix is verified in seconds instead of a rebuild.
#
# Usage:
#   tools/lumen/fast_build.sh                  # configure + build chrome
#   tools/lumen/fast_build.sh chrome media     # configure + build these
#   tools/lumen/fast_build.sh obj/ui/gfx/gfx/harfbuzz_font_skia.o
#                                            # build one object (the path printed
#                                            # in a FAILED: line) - seconds
#   tools/lumen/fast_build.sh --check ui/gfx/render_text_harfbuzz.cc
#   tools/lumen/fast_build.sh --check a.cc b.cc
#                                            # syntax-only check of these files
#                                            # with ninja's own flags, in
#                                            # parallel (CHECK_JOBS overrides
#                                            # the job count)
#   tools/lumen/fast_build.sh --check a.cc -- -DENABLE_EXTRA_LOGGING
#                                            # flags after -- are appended to the
#                                            # recorded command
#   OUT_DIR=out/dbg tools/lumen/fast_build.sh   # a second, differently named tree
#
# Run it from the checkout root, with depot_tools on PATH for gn/autoninja.
#
# --check reads <out>/compile_commands.json, strips the -c/-o/-MF/dependency
# arguments from the recorded command, appends -fsyntax-only and runs it in the
# directory gn recorded, so include paths, defines, sysroot and --target are
# exactly what the real build uses. It catches what the compiler front end
# rejects (missing headers, wrong signatures, template/constexpr/override
# errors) in a second or two. It does not catch codegen errors, inline asm, or
# link errors - build the object for those. A generated header the file
# includes must already exist: if the check reports one missing, build the
# target that generates it once, then re-run the check.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
cd "$here/../.."
# Turns a compile_commands.json entry into a -fsyntax-only command line.
helper=$here/compile_command.py

usage() {
  grep '^#   tools/lumen/fast_build.sh' "$here/fast_build.sh" | sed 's/^#   //'
}

out=${OUT_DIR:-out/fast}
mode=build

while [ $# -gt 0 ]; do
  case "$1" in
    --check | -c)
      mode=check
      shift
      ;;
    --help | -h)
      usage
      exit 0
      ;;
    *)
      break
      ;;
  esac
done

if [ "$mode" = build ] && [ "${1:-}" = "--" ]; then
  shift
fi

targets=("$@")
if [ "$mode" = build ] && [ ${#targets[@]} -eq 0 ]; then
  targets=(chrome)
fi

if [ ! -f build/config/BUILDCONFIG.gn ]; then
  echo "fast_build: run this from a Chromium checkout (no build/config found)" >&2
  exit 1
fi

# LDE builds the Wayland Ozone platform by default (lde_ozone_platform_wayland
# in build/config/ozone.gni), and its sources come from DEPS. Warn only: a
# build with that arg off does not need them, and gn names the real missing
# file when it is on.
if [ ! -d third_party/wayland/src/src ]; then
  echo "fast_build: third_party/wayland/src is empty; run 'gclient sync'." >&2
  echo "fast_build: lde_ozone_platform_wayland (on by default) needs it." >&2
fi

# Syntax-check one file with the flags gn recorded for it.
syntax_check() {
  local src=$1
  shift
  local -a extra=("$@")
  local -a parts=() argv=()
  local tmp dir cc cc_path rc=0 start ms

  tmp=$(mktemp)
  # The helper prints the working directory and then one argv entry per
  # NUL-terminated record, so quoting in the recorded command cannot break the
  # argument list.
  if ! python3 "$helper" "$ccdb" "$src" -- "${extra[@]}" >"$tmp"; then
    rm -f "$tmp"
    return 1
  fi
  mapfile -d '' -t parts <"$tmp"
  rm -f "$tmp"

  dir=${parts[0]}
  argv=("${parts[@]:1}")
  cc=${argv[0]}

  case "$cc" in
    /*) cc_path=$cc ;;
    *) cc_path=$dir/$cc ;;
  esac
  if [ ! -x "$cc_path" ]; then
    echo "fast_build: compiler '$cc' not found under $dir" >&2
    echo "fast_build: the toolchain lives in third_party/llvm-build - gclient sync" >&2
    return 1
  fi

  echo "fast_build: checking $src"
  start=$(date +%s%N)
  # errexit would end the function before the timing line; capture instead.
  (cd "$dir" && "${argv[@]}") || rc=$?
  ms=$((($(date +%s%N) - start) / 1000000))

  if [ "$rc" -eq 0 ]; then
    echo "fast_build: $src syntax OK (${ms} ms)"
  else
    echo "fast_build: $src syntax FAILED (${ms} ms)" >&2
  fi
  return "$rc"
}

# autoninja picks -j for this machine; keep it if depot_tools is missing.
ninja_bin=autoninja
if ! command -v autoninja >/dev/null 2>&1; then
  ninja_bin=ninja
fi

if [ "$mode" = check ]; then
  files=()
  extra=()
  while [ $# -gt 0 ]; do
    case "$1" in
      --)
        shift
        extra=("$@")
        break
        ;;
      *)
        files+=("$1")
        shift
        ;;
    esac
  done
  if [ ${#files[@]} -eq 0 ]; then
    echo "fast_build: --check needs at least one source file" >&2
    exit 2
  fi

  ccdb=$out/compile_commands.json
  if [ ! -s "$ccdb" ] ||
    { [ -f "$out/build.ninja" ] && [ "$out/build.ninja" -nt "$ccdb" ]; }; then
    if [ ! -f "$out/args.gn" ]; then
      echo "fast_build: $out is not configured; run tools/lumen/fast_build.sh" >&2
      echo "fast_build: once to create it, or set OUT_DIR to an existing tree" >&2
      exit 1
    fi
    if ! command -v gn >/dev/null 2>&1; then
      echo "fast_build: gn is not on PATH (depot_tools); cannot write $ccdb" >&2
      exit 1
    fi
    # One-off: gn writes the database for every file in the default toolchain.
    echo "fast_build: writing $ccdb (gn gen --export-compile-commands)"
    gn gen "$out" --export-compile-commands --fail-on-unused-args
  fi

  check_jobs=${CHECK_JOBS:-$(nproc 2>/dev/null || echo 1)}
  if ! [[ "$check_jobs" =~ ^[1-9][0-9]*$ ]]; then
    check_jobs=1
  fi
  results=$(mktemp -d)
  trap 'rm -rf "$results"' EXIT
  failed=0
  running=0
  index=0
  for src in "${files[@]}"; do
    index=$((index + 1))
    (
      if syntax_check "$src" ${extra[@]+"${extra[@]}"}; then
        echo 0 > "$results/$index.rc"
      else
        echo 1 > "$results/$index.rc"
      fi
    ) &
    running=$((running + 1))
    if [ "$running" -ge "$check_jobs" ]; then
      wait -n || true
      running=$((running - 1))
    fi
  done
  wait || true
  for ((i = 1; i <= index; i++)); do
    if [ "$(cat "$results/$i.rc" 2>/dev/null || echo 1)" != 0 ]; then
      failed=1
    fi
  done
  exit "$failed"
fi

# cc_wrapper is the hook build/toolchain/cc_wrapper.gni provides. It cannot be
# combined with use_remoteexec (gn asserts), but it does combine with siso.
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
args_content=$(cat <<EOF
# Written by tools/lumen/fast_build.sh - edit the script, not this file, or
# your next run overwrites it. Keep a hand-tuned output directory if you need
# symbols, is_official_build or a non-ChromeOS target.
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

# Cut per-file work: no Chrome clang plugins, no automatic stack
# initialisation, no precompiled headers, no alloc-token sanitizer, and no
# UBSan hardening traps.
clang_use_chrome_plugins = false
init_stack_vars = false
enable_precompiled_headers = false
use_alloc_token = false
enable_ubsan_hardening = false

# -O1 (selected by optimize_for_fuzzing) is cheaper to compile than ChromeOS's
# default -Os; this trades some run-time speed for build speed.
optimize_for_fuzzing = true

# Identical-code folding adds link time and is not needed for local builds.
use_icf = false
EOF
)

if [ -n "$wrapper" ]; then
  args_content+=$'\n'"cc_wrapper = \"$wrapper\""
else
  echo "fast_build: no sccache or ccache on PATH - builds will not be cached." >&2
  echo "fast_build: 'apt install ccache' or 'cargo install sccache' helps most." >&2
fi

# siso is a drop-in ninja replacement that avoids most stat/disk I/O and shares
# one address space across actions; gn's siso.gni only exposes the switch, so
# autoninja needs this in args.gn to dispatch siso instead of ninja.
if command -v siso >/dev/null 2>&1; then
  args_content+=$'\n'"use_siso = true"
else
  echo "fast_build: siso not on PATH - building with ninja (siso is faster)." >&2
fi

# Rewrite args.gn only when its content changes. An unchanged args.gn lets
# ninja skip regenerating the build files, so a normal edit/build loop does not
# pay for gn gen every time. When gn gen does run, --fail-on-unused-args catches
# an arg this checkout no longer has, and --export-compile-commands writes the
# database --check reads.
args_changed=0
if [ ! -f "$out/args.gn" ] || [ "$(cat "$out/args.gn")" != "$args_content" ]; then
  printf '%s\n' "$args_content" > "$out/args.gn"
  args_changed=1
fi

if [ "$args_changed" -eq 1 ] || [ ! -f "$out/build.ninja" ] ||
  [ ! -s "$out/compile_commands.json" ]; then
  gn gen "$out" --export-compile-commands --fail-on-unused-args
fi

echo "fast_build: $ninja_bin -C $out -k 0 ${targets[*]}"
NINJA_STATUS="${NINJA_STATUS:-[%f/%t %es] }" \
  "$ninja_bin" -C "$out" -k 0 "${targets[@]}"
