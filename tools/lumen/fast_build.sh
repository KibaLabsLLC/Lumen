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
#     ninja would use, so a fix is verified in seconds instead of a rebuild;
#   * every build runs that check over the whole tree first, always, and exits
#     non-zero on the first real error without running ninja at all, so a broken
#     include surfaces in minutes rather than an hour into the build. There is
#     no way to skip it: a build that has not been checked is not started.
#     Sources that share a target's flags are compiled in batches, and results
#     are cached under <out>/.syntax_check: a re-run only checks files whose
#     source, flags or recorded headers changed. CHECK_JOBS sets the parallelism
#     (default: one job per core).
#
# Usage:
#   tools/lumen/fast_build.sh                  # configure + check + build chrome
#   tools/lumen/fast_build.sh chrome media     # configure + check + build these
#   tools/lumen/fast_build.sh --no-cache       # tree check, ignoring results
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
#   OUT_DIR=out/Release tools/lumen/fast_build.sh --check-tree
#                                            # the tree check alone, on an output
#                                            # directory another build owns. Needs
#                                            # that build to have configured with
#                                            # gn gen --export-compile-commands; it
#                                            # writes nothing there and never runs
#                                            # ninja, so CI and a PKGBUILD can call
#                                            # it before their own build step and
#                                            # get a non-zero exit on the first
#                                            # broken file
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
# link errors - build the object for those. A generated header the file
# includes must already exist: if the check reports one missing, build the
# target that generates it once, then re-run the check.
#
# The tree-wide pass after gn gen uses the same rewrite for every C/C++ file in
# the database, and it runs on every build. gn gen does not build generated
# headers, so a file whose only error is one of those is reported as skipped
# instead of failing the pass (the list of files ninja can produce is read from
# `ninja -t targets all`); every other error stops the run before ninja starts.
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
check_cache=1

while [ $# -gt 0 ]; do
  case "$1" in
    --check | -c)
      mode=check
      shift
      ;;
    --check-tree | --check-only)
      mode=tree
      shift
      ;;
    --no-check | --skip-check)
      echo "fast_build: the tree check always runs before the build and cannot be" >&2
      echo "fast_build: skipped; a failure there stops the run and exits non-zero." >&2
      exit 2
      ;;
    --no-cache)
      check_cache=0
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

# Older callers passed SKIP_CHECK=1 to bypass the check. That is deliberately
# no longer possible, so say so instead of quietly building an unchecked tree.
if [ "${SKIP_CHECK:-0}" != "0" ]; then
  echo "fast_build: SKIP_CHECK is no longer supported - the tree check always runs" >&2
  echo "fast_build: before the build and exits non-zero when it finds an error." >&2
  exit 2
fi

if [ "$mode" = build ] && [ "${1:-}" = "--" ]; then
  shift
fi

targets=("$@")
if [ "$mode" = build ] && [ ${#targets[@]} -eq 0 ]; then
  targets=(chrome)
fi
if [ "$mode" = tree ] && [ ${#targets[@]} -ne 0 ]; then
  echo "fast_build: --check-tree checks the whole tree and takes no targets" >&2
  exit 2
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

# autoninja picks -j for this machine; keep it if depot_tools is missing. The
# tree check needs it only for the list of files a build can produce, which is
# how a generated header is told apart from a missing one.
ninja_bin=autoninja
if ! command -v autoninja >/dev/null 2>&1; then
  ninja_bin=ninja
fi

# The whole-tree pass. The caller has made sure $ccdb exists; this only runs
# the front end over it. A header only ninja can generate is not a breakage, so
# the list of files ninja knows how to produce is handed over as well.
tree_check() {
  local -a cache_args=()
  local known rc=0
  if [ "$check_cache" = 0 ]; then
    cache_args+=(--no-cache)
  fi
  known=$(mktemp)
  if ! "$ninja_bin" -C "$out" -t targets all >"$known" 2>/dev/null; then
    : >"$known"
    echo "fast_build: could not read the target list from $ninja_bin; headers that" >&2
    echo "fast_build: ninja has not generated yet will be reported as missing." >&2
  fi
  python3 "$helper" --tree "$ccdb" --known-outputs "$known" \
    --jobs "${CHECK_JOBS:-0}" ${cache_args[@]+"${cache_args[@]}"} || rc=$?
  rm -f "$known"
  return "$rc"
}

# --check-tree is what a build that this script does not drive (CI, a PKGBUILD
# with its own output directory and its own args) calls before it starts
# compiling. It never configures anything: no args.gn is written and no gn gen
# runs, because regenerating somebody else's output directory without their
# flags (--root-target, --root, the args themselves) can replace a working
# graph with a wrong one. It reads the compile database that gn wrote when that
# build was configured, so the check runs with exactly the commands that build
# will run, and fails if the database is missing rather than guessing.
if [ "$mode" = tree ]; then
  if [ ! -f "$out/args.gn" ]; then
    echo "fast_build: $out/args.gn does not exist, so there is no build to check" >&2
    echo "fast_build: point OUT_DIR at the output directory the build uses" >&2
    exit 1
  fi
  if ! command -v python3 >/dev/null 2>&1; then
    echo "fast_build: python3 is required for the tree check" >&2
    exit 1
  fi

  ccdb=$out/compile_commands.json
  if [ ! -s "$ccdb" ]; then
    echo "fast_build: $ccdb is missing, so there are no recorded commands to" >&2
    echo "fast_build: check. Configure the build with --export-compile-commands," >&2
    echo "fast_build: e.g. gn gen $out --export-compile-commands <its other flags>," >&2
    echo "fast_build: and run this again before the build. This mode does not run" >&2
    echo "fast_build: gn gen itself: it would have to guess the flags that build" >&2
    echo "fast_build: configures with, and a wrong guess rewrites its graph." >&2
    exit 1
  fi
  if [ "$out/args.gn" -nt "$ccdb" ]; then
    echo "fast_build: $out/args.gn is newer than $ccdb, so the recorded commands" >&2
    echo "fast_build: are from an older configuration. Re-run the gn gen that" >&2
    echo "fast_build: writes this directory before checking the tree." >&2
    exit 1
  fi

  if ! tree_check; then
    echo "fast_build: tree check failed - the build that comes next would fail" >&2
    exit 1
  fi
  exit 0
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
cat > "$out/args.gn" <<EOF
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
EOF

if [ -n "$wrapper" ]; then
  echo "cc_wrapper = \"$wrapper\"" >> "$out/args.gn"
else
  echo "fast_build: no sccache or ccache on PATH - builds will not be cached." >&2
  echo "fast_build: 'apt install ccache' or 'cargo install sccache' helps most." >&2
fi

# siso is a drop-in ninja replacement that avoids most stat/disk I/O and shares
# one address space across actions; gn's siso.gni only exposes the switch, so
# autoninja needs this in args.gn to dispatch siso instead of ninja.
if command -v siso >/dev/null 2>&1; then
  echo "use_siso = true" >> "$out/args.gn"
else
  echo "fast_build: siso not on PATH - building with ninja (siso is faster)." >&2
fi

# gn re-reads every BUILD.gn on any change; --fail-on-unused-args catches an
# arg this checkout no longer has instead of silently ignoring it. The exported
# database is what the tree check reads, so it is always written; it costs gn
# time and a few hundred megabytes on disk, which is the price of checking.
gn gen "$out" --export-compile-commands --fail-on-unused-args

ccdb=$out/compile_commands.json
if [ ! -s "$ccdb" ]; then
  echo "fast_build: gn wrote no $ccdb - cannot check the tree, so not building" >&2
  exit 1
fi
if ! command -v python3 >/dev/null 2>&1; then
  echo "fast_build: python3 is required for the tree check, and it always runs" >&2
  exit 1
fi

# Run the front end over every translation unit before spending an hour on a
# build that will fail on the first broken include. This is not optional: a
# failure here exits non-zero and ninja never starts.
if ! tree_check; then
  echo "fast_build: tree check failed - stopping before the build, nothing was compiled" >&2
  exit 1
fi

echo "fast_build: $ninja_bin -C $out -k 0 ${targets[*]}"
NINJA_STATUS="${NINJA_STATUS:-[%f/%t %es] }" \
  "$ninja_bin" -C "$out" -k 0 "${targets[@]}"
