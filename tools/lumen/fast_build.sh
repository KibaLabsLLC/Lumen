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
#     file instead of failing again on the next one an hour later;
#   * --check compiles a single file with -fsyntax-only and the exact flags
#     ninja would use, so a fix is verified in seconds instead of a rebuild;
#   * every build runs that check over the whole tree first and stops at the
#     first real error, so a broken include surfaces in minutes rather than an
#     hour into the build. It produces no objects, so nothing caches it: on 4
#     cores it costs a noticeable share of a full build every time. CHECK_JOBS
#     sets the parallelism (default: one job per core).
#
# Usage:
#   tools/lumen/fast_build.sh                  # configure + build chrome
#   tools/lumen/fast_build.sh chrome media     # configure + build these targets
#   tools/lumen/fast_build.sh obj/ui/gfx/gfx/harfbuzz_font_skia.o
#                                            # build one object (the path printed
#                                            # in a FAILED: line) - seconds
#   tools/lumen/fast_build.sh --check ui/gfx/render_text_harfbuzz.cc
#   tools/lumen/fast_build.sh --check a.cc b.cc
#                                            # syntax-only check of these files
#                                            # with ninja's own flags
#   tools/lumen/fast_build.sh --check a.cc -- -DENABLE_EXTRA_LOGGING
#                                            # flags after -- are appended to the
#                                            # recorded command
#   OUT_DIR=out/dbg tools/lumen/fast_build.sh   # a second, differently named tree
#   CHECK_JOBS=2 tools/lumen/fast_build.sh     # the tree check on two cores
#
# Run it from the checkout root, with depot_tools on PATH for gn/autoninja.
#
# --check reads <out>/compile_commands.json, strips the -c/-o/-MF/dependency
# arguments from the recorded command, appends -fsyntax-only and runs it in the
# directory gn recorded, so include paths, defines, sysroot and --target are
# exactly what the real build uses. It catches what the compiler front end
# rejects (missing headers, wrong signatures, template/constexpr/override
# errors) in a second or two. It does not catch codegen errors, inline asm, or
# link errors - build the object for those. A header the file includes that is
# generated at build time (buildflags.h, a mojom/protoc output) must already
# exist: if the check reports one missing, build the target that generates it
# once, then re-run the check.
#
# The tree-wide pass after gn gen uses the same rewrite for every C/C++ file in
# the database. gn gen does not build generated headers, so a file whose only
# error is one of those is reported as skipped instead of failing the pass (the
# list of files ninja can produce is read from `ninja -t targets all`); every
# other error stops the run before ninja starts.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
cd "$here/../.."
# Turns a compile_commands.json entry into a -fsyntax-only command line.
helper=$here/compile_command.py

out=${OUT_DIR:-out/fast}

mode=build
case "${1:-}" in
  --check | -c)
    mode=check
    shift
    ;;
esac

targets=("$@")
if [ "$mode" = build ] && [ ${#targets[@]} -eq 0 ]; then
  targets=(chrome)
fi

if [ ! -f build/config/BUILDCONFIG.gn ]; then
  echo "fast_build: run this from a Chromium checkout (no build/config found)" >&2
  exit 1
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
  if [ ! -s "$ccdb" ]; then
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

  failed=0
  for src in "${files[@]}"; do
    if ! syntax_check "$src" ${extra[@]+"${extra[@]}"}; then
      failed=1
    fi
  done
  exit "$failed"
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
# arg this checkout no longer has instead of silently ignoring it. The exported
# database is what the tree check below reads.
gn gen "$out" --export-compile-commands --fail-on-unused-args

# autoninja picks -j for this machine; keep it if depot_tools is missing.
ninja_bin=autoninja
if ! command -v autoninja >/dev/null 2>&1; then
  ninja_bin=ninja
fi

ccdb=$out/compile_commands.json
if [ ! -s "$ccdb" ]; then
  echo "fast_build: gn wrote no $ccdb - cannot check the tree" >&2
  exit 1
fi

# Run the front end over every translation unit before spending an hour on a
# build that will fail on the first broken include. Generated headers only
# appear once ninja builds their targets, so hand the check the list of files
# ninja knows how to produce: a missing one of those is not a breakage.
known=$(mktemp)
"$ninja_bin" -C "$out" -t targets all >"$known" 2>/dev/null || : >"$known"
if ! python3 "$helper" --tree "$ccdb" --known-outputs "$known" \
  --jobs "${CHECK_JOBS:-0}"; then
  rm -f "$known"
  echo "fast_build: tree check failed - stopping before the build, nothing was compiled" >&2
  exit 1
fi
rm -f "$known"

echo "fast_build: $ninja_bin -C $out -k 0 ${targets[*]}"
NINJA_STATUS="${NINJA_STATUS:-[%f/%t %es] }" \
  "$ninja_bin" -C "$out" -k 0 "${targets[@]}"
