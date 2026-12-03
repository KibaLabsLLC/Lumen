#!/usr/bin/env python3
# Copyright 2026 The Chromium Authors
# Use of this source code is governed by a BSD-style license that can be
# found in the LICENSE file.
"""Restore the include lines the source import stripped out of C++ sources.

The import that produced this checkout removed every quoted include whose
target it could not find *inside the imported source set*.  That is not the
same as "the include is dead": the line disappears from the calling file while
the header stays part of the build.  Four kinds of target were hit:

  * `partition_alloc/<path>` — the tree lives under
    `base/allocator/partition_allocator/src` and is reached through an
    `include_dirs` entry, so the path never resolves from the checkout root;
  * trees DEPS fills in — `third_party/skia/...`, `v8/...`,
    `third_party/cros_system_api/...`;
  * headers GN generates — `*.mojom.h`, `*_buildflags.h`, `vector_icons.h`,
    `grit/*.h`, `*.pbzero.h`, `ui/chromeos/styles/cros_tokens_color_mappings.h`;
  * headers an `include_dirs` entry points at from outside this checkout —
    `third_party/crubit/support/annotations.h` is shipped inside the Rust
    toolchain (`third_party/rust-toolchain/lib`), so no such file exists at the
    root even though every annotation in `//base` and `//url` needs it;
  * trees this fork does not have at all — `//chrome` (stubbed), `//ios`,
    `//chromecast`, `//android_webview`.

Only the last group should stay deleted.  Everything else is invisible until
something compiles the file, which is why the build failed one identifier at a
time (`kPtrTagMask`, `BUILDFLAG_INTERNAL_RUST_ALLOCATOR_USES_PARTITION_ALLOC`,
...) instead of at once.

This script rebuilds the lines from an upstream copy of the same file.  The
copy comes from upstream `main` and, with `--tag`, from an older upstream tag;
for each file the copy whose non-include lines match this checkout best is the
one used, because `main` has moved on since the import and no longer lists
includes that this tree still needs (`partition_address_space.h` needs
`tagging.h`, which `main` replaced with `untagged_addr.h`).  With
`--oracle-tree` the copies are read from local trees instead of fetched, which
is the only practical way to compare tens of thousands of files.

The restoration itself is conservative:

  * the local file is aligned against the oracle copy, and inside a region the
    import emptied, each quoted include line that this checkout lacks is put
    back at its upstream position.  A region whose local side still holds text
    is a real edit to this checkout and is left alone, and the whole file is
    skipped when its non-include lines differ from the copy's by more than
    `MIN_BODY_MATCH`;
  * includes into the trees this fork does not build are never restored, and
    files under those trees are never touched;
  * the line is dropped if the file already includes that path, so a re-run
    cannot duplicate anything;
  * nothing but include lines is ever added: no line is removed, changed or
    reordered, and blank-line spacing around the restored includes is the
    upstream spacing.

Typical use:

  # PartitionAlloc's own includes, comparing against upstream `main`.
  python3 tools/gn_import_repair/repair_includes.py --check

  # Every file, against the tag this checkout was cut from.
  python3 tools/gn_import_repair/repair_includes.py --check --all-files \\
      --oracle-tree /tmp/era159 --subtree ash --subtree components
  python3 tools/gn_import_repair/repair_includes.py --apply --all-files \\
      --oracle-tree /tmp/era159 --subtree ash
"""

import argparse
import base64
import concurrent.futures
import difflib
import os
import pathlib
import re
import sys
import urllib.error
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[2]
UPSTREAM_URL = 'https://raw.githubusercontent.com/chromium/chromium/main/'
# Same content at a released tag, for a checkout whose sources predate `main`.
UPSTREAM_TAG_URL = ('https://chromium.googlesource.com/chromium/src/+/'
                    'refs/tags/{tag}/')
# How close a copy's non-include lines must be to this checkout's before it is
# trusted as the oracle for a file.
MIN_BODY_MATCH = 0.90

# Trees this fork does not build.  An include into one of them is the import
# doing the right thing, and a file under one of them is never edited.
SKIP_PREFIXES = ('chrome/', 'ios/', 'chromecast/', 'android_webview/')
# In the default (PartitionAlloc-only) mode, the only includes restored.
PA_PREFIXES = ('partition_alloc/',)

INCLUDE_RE = re.compile(r'^\s*#\s*include\s+"([^"]+)"[ \t]*(?://.*)?$')
# An X-macro list: `#define IMPL_BCP47_LANGUAGE(tag) tag,`, the include that
# expands into the entries, then `#undef IMPL_BCP47_LANGUAGE`.  A pair with
# nothing between it has had that include stripped, and the list then expands
# to nothing at all; see `empty_macro_blocks`.
DEFINE_NAME_RE = re.compile(r'^\s*#\s*define\s+([A-Za-z_]\w*)')
UNDEF_NAME_RE = re.compile(r'^\s*#\s*undef\s+([A-Za-z_]\w*)\s*$')
COMMENT_LINE_RE = re.compile(r'^\s*(?://|/\*)')
# A comment anywhere in a line, including the `/* place-holder */` a
# documentation example puts where a macro's body would be.
COMMENT_SPAN_RE = re.compile(r'/\*.*?\*/|//.*$')
# An include of something the build supplies rather than this checkout (the
# standard library, libc).  These lines are never restored, but they are
# include lines all the same: counting them as body text made a file whose
# oracle copy only lacks an angle include look unlike the oracle, and a file
# judged unlike its oracle is never compared at all
# (`ash/app_list/model/search/search_box_model.h`).
ANGLE_INCLUDE_RE = re.compile(r'^\s*#\s*include\s+<[^>]+>[ \t]*(?://.*)?$')
# The same, keeping the angled path, for reading a header name back out.
ANGLE_NAME_RE = re.compile(r'^\s*#\s*include\s+<([^>]+)>')
# Files whose presence in the tree is a signal that PartitionAlloc is in use.
PA_REFERENCE_RE = re.compile(r'PA_BUILDFLAG\(|PA_DCHECK|PA_CHECK\b|'
                             r'PA_COMPONENT_EXPORT|PA_NOMERGE|PA_UNLIKELY|'
                             r'PA_LIKELY|PA_IMMEDIATE_CRASH|PA_ALWAYS_INLINE|'
                             r'partition_alloc::|namespace partition_alloc|'
                             r'base::allocator::|PartitionAlloc')
PA_SUBTREE = pathlib.Path('base/allocator/partition_allocator/src')

# Every language the build compiles from this tree.  C and Objective-C files
# are stripped by the same import, and a `.c` file with a missing include fails
# the same way as a `.cc` (`third_party/zlib/contrib/optimizations/inflate.c`
# lost `#include "inffixed.h"` and the fixed-code tables with it).
SOURCE_EXTS = ('.cc', '.h', '.cpp', '.mm', '.hpp', '.inc', '.ipp', '.c',
               '.cxx', '.m', '.hh', '.hxx')
SKIP_DIRS = {'.git', '.agents', '.claude', 'out', 'node_modules'}

# Headers GN writes into the generated directory, so they never exist in the
# source tree.  Anything naming one is a real include of a real header.
#
# One entry per way a template writes a name the GN text never spells out: a
# `mojom("foo")` target never writes "foo.mojom.h" anywhere in its file.  A
# name an `outputs` list does give is found by `Tree.gen_outputs` instead.  The
# `.rs.h` and `_jni.h` entries are the last word, not the first: the build-file
# guards ahead of them (`cxx_bindings`, `generate_jni`) refuse a header nothing
# generates, and a header those cannot judge - a binding whose `.rs` is not in
# the checkout - falls through to here and resolves.
GENERATED_PATTERNS = (
    re.compile(r'\.mojom(-[a-z-]+)?\.h$'),
    re.compile(r'\.test-mojom(-forward|-shared|-test-utils)?\.h$'),
    re.compile(r'_jni\.h$'),
    re.compile(r'\.rs\.h$'),
    re.compile(r'/manifest_types\.h$'),
    re.compile(r'/skia_commit_hash\.h$'),
    re.compile(r'/gpu_lists_version\.h$'),
    re.compile(r'_buildflags\.h$'),
    re.compile(r'/vector_icons\.h$'),
    re.compile(r'/grit/.*\.h$'),
    re.compile(r'\.pbzero\.h$'),
    re.compile(r'\.pb\.h$'),
    re.compile(r'^gen/'),
)
# Kept for the default mode: `buildflag_header("buildflags")` in the
# partition_alloc BUILD.gn is the one this tree needs.
GENERATED_HEADERS = {
    'partition_alloc/buildflags.h',
}
# A GN template writes its header under the target's name, e.g.
# `"$target_gen_dir/${original_target_name}_color_mappings.h"` in
# style_variable_generator.gni: the suffix is what follows the name.
TARGET_SUFFIX_RE = re.compile(
    r'\$(?:\{(?:original_)?target_name\}|(?:original_)?target_name)'
    r'([^"$]*\.h)\b')
# A target declaration, `style_variable_generator("cros_tokens")`.
TARGET_RE = re.compile(r'^\s*[a-z_]+\s*\(\s*"([^"$]+)"\s*\)', re.MULTILINE)
# `include_dirs = [ ... ]` / `include_dirs += [ ... ]`, over several lines.
INCLUDE_DIRS_RE = re.compile(r'include_dirs\s*\+?=\s*\[([^\]]*)\]')
# A `import("//foo/bar.gni")`, whose text a directory's build rules share.
IMPORT_RE = re.compile(r'^\s*import\s*\(\s*"([^"]+)"\s*\)', re.MULTILINE)
# What GN substitutes into a string: `$target_gen_dir`, `${proto}`,
# `{{source_name_part}}`.  Splitting a quoted string on these leaves the
# literal tail the substituted name is written to (`.h`, `-inc.cc`).
INTERPOLATION_RE = re.compile(r'\$\{[^}]*\}|\$[A-Za-z_]\w*|\{\{[^}]*\}\}')
# `<source>.test-mojom-blink.h`: the Mojo generator names its variants after
# the `.mojom` source it read.
MOJOM_VARIANT_RE = re.compile(r'([A-Za-z0-9_]+)\.(?:test-)?mojom')
# The first interpolation of a path under the gen root, which is where the
# build writes a file for another directory to include.
ROOT_GEN_DIR_RE = re.compile(r'\$\{root_gen_dir\}|\$root_gen_dir\b')
# The caller's own gen directory, which an imported template writes into
# (`"${target_gen_dir}/${invoker.output_name}.h"` reads back as the target's
# directory here).
TARGET_GEN_DIR_RE = re.compile(r'\$\{target_gen_dir\}|\$target_gen_dir\b')
# The files a GN action or copy target writes; any extension, not just `.h`.
OUTPUTS_RE = re.compile(r'outputs\s*\+?=\s*\[([^\]]*)\]')
# The Rust files a BUILD.gn hands to the cxx bridge, the crate root a
# `cxx_bindings` list may name as `crate_root`, and the Crubit attributes that
# make a C++ header from a crate.
# The value side of a `cxx_bindings` assignment is a list in most targets,
# but the tree also writes it as a name standing for a list
# (`skia_rust_common_ffi_cxx_bridge_srcs`) or as `rebase_path(<name>, ".",
# "src")`, which is how `//third_party/openh264rs` names its bindings.  A
# future import that strips `<binding>.rs.h` must still be restorable for all
# three spellings, so the whole expression is read, not just a literal list.
CXX_BINDINGS_RE = re.compile(
    r'cxx_bindings\s*\+?=\s*(\[[^\]]*\]|rebase_path\s*\([^)]*\)'
    r'|[A-Za-z_]\w*)')
# `rebase_path(paths, new_base, old_base)`: the build reads `paths` under
# `old_base` and writes them relative to `new_base`.
REBASE_PATH_RE = re.compile(
    r'rebase_path\s*\(\s*(.+?)\s*,\s*"([^"]*)"\s*,\s*"([^"]*)"\s*\)',
    re.S)
# `name = <expression>` at the top level of a GN file: where the list a
# `cxx_bindings` line names by identifier is defined.
GN_ASSIGN_RE = re.compile(r'^[ \t]*([A-Za-z_]\w*)\s*=\s*(\S.*?)\s*$',
                          re.MULTILINE)
CRATE_ROOT_RE = re.compile(r'crate_root\s*=\s*"([^"]+)"')
CRATE_NAME_RE = re.compile(r'crate_name\s*=\s*"([^"]+)"')
CPP_API_RE = re.compile(r'cpp_api_from_rust\s*=\s*\{([^}]*)\}')
H_OUT_RE = re.compile(r'h_out\s*=\s*"([^"]+)"')
# `generate_jni("target") { sources = [ ".../Foo.java" ] }`: the java sources a
# directory's jni target turns into `<dir>/<target>/Foo_jni.h`.
GENERATE_JNI_RE = re.compile(r'generate_jni\(\s*"([^"]+)"\s*\)\s*\{([^}]*)\}',
                             re.MULTILINE)


def _collect_jni_headers(tree, rel_dir, text):
  """Index the `_jni.h` headers one directory's `generate_jni` targets make.

  The jni generator writes one header per `sources` entry, under
  `<dir>/<target>/<Java class>_jni.h`.  An include of a header whose class is
  not in that list names something this tree never generates; see
  `Tree.jni_header_generated`.
  """
  for match in GENERATE_JNI_RE.finditer(text):
    sources = re.search(r'sources\s*\+?=\s*\[([^\]]*)\]', match.group(2))
    if not sources:
      continue
    names = re.findall(r'"([^"]+)"', sources.group(1))
    # A source outside this directory (`//chrome/browser/ui/android/...`) is
    # a class this checkout does not carry, so the target cannot be judged
    # from the files here: `OmniboxActionFactory_jni.h` is real upstream and
    # comes from `//chrome`, which this fork stubs out.
    external = any(name.startswith('//') for name in names)
    stems = {os.path.basename(name)[:-len('.java')]
             for name in names if name.endswith('.java')}
    tree.jni_sources[(rel_dir, match.group(1))] = None if external else stems


def _gn_texts(rel_dir, text):
  """This GN file and the `.gni` files it imports, in that order.

  A list a `cxx_bindings` line names by identifier is often defined in an
  imported `.gni` (`openh264rs_cxx_bindings` comes from
  `//third_party/openh264rs/src/sources.gni`), so the definitions are looked
  for in both.
  """
  texts = [text]
  for match in IMPORT_RE.finditer(text):
    imported = match.group(1)
    path = (ROOT / imported[2:] if imported.startswith('//')
            else ROOT / rel_dir / imported)
    try:
      texts.append(path.read_text(errors='replace'))
    except OSError:
      continue
  return texts


def _gn_definitions(texts):
  """`name = <expression>` for every name a GN text assigns."""
  definitions = {}
  for text in texts:
    for match in GN_ASSIGN_RE.finditer(text):
      definitions.setdefault(match.group(1), match.group(2))
  return definitions


def _gn_paths(expression, definitions, depth=0):
  """The paths a GN expression names, or None when it cannot be read here.

  A quoted path, a literal list, a name standing for one and
  `rebase_path(<paths>, new_base, old_base)` are what this tree's
  `cxx_bindings` lines use.  `rebase_path` from `"."` of paths read under
  `old_base` writes each with that base in front, which is the path the cxx
  bridge then generates `<path>.h` for.  An identifier the list names is left
  for the caller, which knows `crate_root` is per target.
  """
  if depth > 4:
    return None
  expression = expression.strip()
  quoted = re.fullmatch(r'"([^"]*)"', expression)
  if quoted:
    return [quoted.group(1)]
  unrebased = REBASE_PATH_RE.fullmatch(expression)
  if unrebased:
    paths = _gn_paths(unrebased.group(1), definitions, depth + 1)
    if paths is None:
      return None
    new_base = unrebased.group(2).strip('/')
    old_base = unrebased.group(3).strip('/')
    if new_base in ('', '.') and old_base not in ('', '.'):
      return [f'{old_base}/{path}' if not path.startswith('/') else path
              for path in paths]
    if new_base == old_base:
      return paths
    return None
  if expression.startswith('[') and expression.endswith(']'):
    return [match.group(1) if match.group(1) is not None else match.group(2)
            for match in re.finditer(r'"([^"]*)"|([A-Za-z_]\w*)',
                                     expression[1:-1])]
  if re.fullmatch(r'[A-Za-z_]\w*', expression):
    definition = definitions.get(expression)
    if definition is not None:
      return _gn_paths(definition, definitions, depth + 1)
  return None


def _collect_rust_bindings(tree, rel_dir, text):
  """Index the C++ headers one directory's BUILD.gn makes from Rust.

  The cxx bridge writes `<binding>.h` into `gen/` for exactly the files a
  target lists in `cxx_bindings`, and `cpp_api_from_rust` writes
  `gen/<dir>/<target or crate>.h`.  Those are the only Rust headers this tree
  can build, so they are the only ones an include may name; see
  `Tree.cxx_header_generated`.
  """
  definitions = _gn_definitions(_gn_texts(rel_dir, text))
  bindings = set()
  for match in CXX_BINDINGS_RE.finditer(text):
    paths = _gn_paths(match.group(1), definitions)
    if paths is None:
      continue
    # `cxx_bindings = [ crate_root ]` is the binding file itself, and the root
    # is the one declared in this target, not the first one in the file
    # (`test_support`'s own `crate_root` is `test_support.rs`, while the
    # `rust_logger` above it has `lib.rs`).  That root can itself be written
    # as a name or a `rebase_path`, which is why it goes through `_gn_paths`.
    roots = list(CRATE_ROOT_RE.finditer(text, 0, match.start()))
    # `CRATE_ROOT_RE` captures the quoted path itself, so it is a path and
    # not an expression to read again.
    root_paths = [roots[-1].group(1)] if roots else None
    for path in paths:
      if path == 'crate_root':
        bindings.update(root_paths or ())
      elif re.fullmatch(r'[A-Za-z_]\w*', path):
        # A list may name another list (`cxx_bindings = [ some_bindings ]`).
        expanded = _gn_paths(path, definitions)
        bindings.update(entry for entry in (expanded or ())
                        if isinstance(entry, str) and entry != 'crate_root')
      else:
        bindings.add(path)
  if bindings:
    known = tree.cxx_bindings.get(rel_dir, set())
    tree.cxx_bindings[rel_dir] = known | bindings
  for match in CPP_API_RE.finditer(text):
    target = crate = None
    for declaration in TARGET_RE.finditer(text, 0, match.start()):
      target = declaration.group(1)
    for declaration in CRATE_NAME_RE.finditer(text, 0, match.start()):
      crate = declaration.group(1)
    h_out = H_OUT_RE.search(match.group(1))
    if h_out and '$' not in h_out.group(1):
      name = h_out.group(1).rsplit('/', 1)[-1]
    elif crate or target:
      # `h_out` defaults to `${target_gen_dir}/${crate_name or target}.h`.
      name = f'{crate or target}.h'
    else:
      continue
    tree.crubit_headers.add(f'{rel_dir}/{name}' if rel_dir != '.' else name)


def target_refused(include):
  """The import was right to drop this include: the tree is not here."""
  return any(include.startswith(p) for p in SKIP_PREFIXES)


def file_refused(rel):
  return any(rel.startswith(p) for p in SKIP_PREFIXES)


def default_cache():
  """The upstream copy cache, kept next to this checkout's git data."""
  dot_git = ROOT / '.git'
  if dot_git.is_dir():
    return '.git/import_repair_upstream'
  # In a git worktree `.git` is a file naming the real git directory.
  try:
    first = dot_git.read_text().splitlines()[0]
  except (OSError, IndexError):
    return '.import_repair_upstream'
  if not first.startswith('gitdir:'):
    return '.import_repair_upstream'
  git_dir = pathlib.Path(first.split(':', 1)[1].strip())
  return str(git_dir / 'import_repair_upstream')


class Tree:
  """What the build tree provides, honouring include_dirs, DEPS and GN."""

  def __init__(self, oracle_roots=()):
    # Trees DEPS fills in, which an include may be relative to; their files
    # are checked in the oracle copies when the checkout does not have them.
    self.oracle_roots = list(oracle_roots)
    self.by_basename = {}
    # A directory's BUILD.gn, for headers a generator in it writes under the
    # generator's target name (`cros_tokens_color_mappings.h`), which the GN
    # file only spells as `cros_tokens` plus the template's suffix.
    self.gn_by_dir = {}
    self.dir_targets = {}
    self.target_suffixes = set()
    # A directory's own GN text, for the names its build writes: the stems its
    # rules interpolate and the literal tails they write them to.
    self.gn_output_text = {}
    self.generated = {}
    # Full include paths of files a rule writes outside its own directory,
    # spelled `$root_gen_dir/<path>/<name><tail>` in a GN file.
    self.gen_paths = set()
    # `import("//foo/bar.gni")` texts already read, by path, so a directory's
    # rules are parsed once however many directories import them.
    self._gn_imports = {}
    # Inputs a generator turns into a header of the same name
    # (blink's `event_type_names.json5` -> `event_type_names.h`).
    self.generator_stems = set()
    # Every name this tree's build writes, by basename: each `outputs` entry
    # whatever its extension, and each `.h` a GN file spells out somewhere
    # (a variable holding the name, a target the template writes a header
    # for).  These are not always headers: `bcp47_languages.inc` is written by
    # an `action` and included from inside a `#define`/`#undef` block, and an
    # include of one is as real as an include of a header.
    self.gen_outputs = set()
    # `buildflags.h` paths a `buildflag_header` target writes, filled on first
    # use by `buildflag_paths`.
    self._buildflag_paths = None
    # Paths added to the include path by a GN config, e.g. skia's
    # `include_dirs = [ "//third_party/skia" ]`: an include is relative to
    # one of these, not to the checkout root.
    self.include_dirs = set()
    # Every directory named by a suffix of its own path, so an include whose
    # parent directory lives under another prefix (`partition_alloc/` is
    # base/allocator/partition_allocator/src/partition_alloc) is known to be
    # this tree's namespace rather than one filled in from outside.
    self.dir_suffixes = set()
    # Rust source files a BUILD.gn lists in `cxx_bindings`, per directory, and
    # the Crubit headers a `cpp_api_from_rust` target writes.  A `.rs.h`
    # header is generated for a listed binding and for nothing else.
    self.cxx_bindings = {}
    self.crubit_headers = set()
    # Java classes per `generate_jni` target, keyed by (directory, target):
    # the jni generator writes `<dir>/<target>/<class>_jni.h` for those.
    self.jni_sources = {}
    for dirpath, dirnames, filenames in os.walk(ROOT):
      dirnames[:] = [d for d in dirnames if d not in SKIP_DIRS]
      rel_dir = os.path.relpath(dirpath, ROOT)
      if rel_dir != '.':
        parts = rel_dir.split(os.sep)
        for start in range(len(parts)):
          self.dir_suffixes.add('/'.join(parts[start:]))
      for name in filenames:
        rel = name if rel_dir == '.' else os.path.join(rel_dir, name)
        self.by_basename.setdefault(name, []).append(rel)
        if name.endswith(('.gn', '.gni')):
          try:
            text = pathlib.Path(ROOT, rel).read_text(errors='replace')
          except OSError:
            continue
          # A file the build writes is named in the GN file that makes it,
          # either by an `outputs` list or by an `.h` the file spells out
          # anywhere (`action`, a variable holding the name).  Both answer the
          # one question `gen_outputs` is asked, so they fill one set.
          self.gen_outputs.update(
              os.path.basename(m) for m in re.findall(r'"([^"\n]+\.h)"', text))
          for block in OUTPUTS_RE.findall(text):
            self.gen_outputs.update(
                os.path.basename(path)
                for path in re.findall(r'"([^"\n]+)"', block))
          # A generated input the GN file names, whose header is written by
          # the generator (blink's `event_interface_names.json5`).
          self.generator_stems.update(
              os.path.basename(m).rsplit('.', 1)[0]
              for m in re.findall(r'"([^"\n]+\.(?:json5|pidl|in))"', text))
          if name == 'BUILD.gn':
            self.gn_by_dir[rel_dir] = text
            self.dir_targets[rel_dir] = set(TARGET_RE.findall(text))
          self.target_suffixes.update(
              suffix for suffix in TARGET_SUFFIX_RE.findall(text)
              if suffix)
          if name == 'BUILD.gn':
            self.gn_output_text[rel_dir] = text
          if name == 'BUILD.gn':
            _collect_rust_bindings(self, rel_dir, text)
            _collect_jni_headers(self, rel_dir, text)
        elif name.endswith(('.json5', '.pidl', '.in', '.tpl', '.tmpl')):
          # `text` still names the previous GN file here if this is not read
          # again, which picks up another directory's `include_dirs`.
          try:
            text = pathlib.Path(ROOT, rel).read_text(errors='replace')
          except OSError:
            continue
          self.generator_stems.add(name.rsplit('.', 1)[0])
          for block in INCLUDE_DIRS_RE.findall(text):
            self.include_dirs.update(
                path[2:] for path in re.findall(r'"([^"]+)"', block)
                if path.startswith('//'))
    self.generated = self._generated_names()
    # (root, include_dir) pairs whose directory exists in that root.
    self.include_dir_roots = []
    for root in (ROOT, *map(pathlib.Path, self.oracle_roots)):
      self.include_dir_roots.append(
          [(str(root), d) for d in self.include_dirs
           if os.path.isdir(os.path.join(root, d))])
    # Directories DEPS fills in after `gclient sync`, from DEPS itself.
    self.deps_dirs = set()
    try:
      deps = (ROOT / 'DEPS').read_text(errors='replace')
    except OSError:
      deps = ''
    for entry in re.findall(r"'src/([^']*)'\s*:", deps):
      self.deps_dirs.add(entry.rstrip('/'))

  def _generated_names(self):
    """Per directory, the stems its build text names and the tails it writes.

    GN spells out very few generated file names whole: it interpolates one -
    `"${proto}.h"`, `"$target_gen_dir/{{source_name_part}}.sb.h"`,
    `"${target_gen_dir}/${invoker.output_name}.h"` - and the stem comes from a
    name the same text holds (`protos = [ "xproto", ... ]`,
    `output_name = "va_stubs"`, `sources = [ "ia2_api_all.idl" ]`).  So
    `<stem><tail>` is a file this directory's build writes into the gen dir,
    and the gen dir is on the include path, which is why a file included as
    `ui/gfx/x/xproto.h` is written as `gen/ui/gfx/x/xproto.h`.

    The text read is the directory's BUILD.gn plus what it imports, because
    the template that writes the tail (`generate_stubs`, `midl`,
    `generated_types`) usually lives in a .gni, while the stem is named at the
    call site.
    """
    cache = {}

    def read(rel):
      if rel not in cache:
        try:
          cache[rel] = pathlib.Path(ROOT, rel).read_text(errors='replace')
        except OSError:
          cache[rel] = ''
      return cache[rel]

    def with_imports(rel):
      # Breadth first, so the directory's own imports are always read: a
      # schema's target lists `import("//extensions/common/api/schema.gni")`
      # alongside mojom.gni, and mojom.gni reaches the cap on its own.
      seen = set()
      parts = []
      todo = [rel]
      while todo and len(seen) < 120:
        current = todo.pop(0)
        if current in seen:
          continue
        seen.add(current)
        body = read(current)
        parts.append(body)
        base = os.path.dirname(current)
        for match in IMPORT_RE.finditer(body):
          imported = match.group(1)
          path = (imported[2:] if imported.startswith('//')
                  else os.path.normpath(os.path.join(base, imported)))
          if path not in seen:
            todo.append(path)
      return '\n'.join(parts)

    generated = {}
    for rel_dir in self.gn_output_text:
      rel = (os.path.join(rel_dir, 'BUILD.gn') if rel_dir != '.'
             else 'BUILD.gn')
      # A commented-out name is not one the build writes.
      text = re.sub(r'(?m)#[^"\n]*$', '', with_imports(rel))
      stems = set()
      tails = set()
      for literal in re.findall(r'"([^"\n]*)"', text):
        tail = INTERPOLATION_RE.split(literal)[-1]
        if (('$' in literal or '{{' in literal) and tail and '.' in tail
            and '/' not in tail):
          tails.add(tail)
        name = INTERPOLATION_RE.sub('', literal.rsplit('/', 1)[-1])
        if name:
          stems.add(name.rsplit('.', 1)[0] if '.' in name else name)
      generated[rel_dir] = (stems, tails)
      # A rule that writes into `$root_gen_dir` names the whole path, so the
      # file sits in another directory's namespace: `probe_sink =
      # "core_probe_sink"` beside `"$root_gen_dir/third_party/blink/renderer/
      # core/${probe_sink}.h"` is `third_party/blink/renderer/core/
      # core_probe_sink.h`, which is how the include spells it.
      values = {}
      for match in re.finditer(r'(?m)^\s*(\w+)\s*=\s*"([^"\n]*)"', text):
        values.setdefault(match.group(1), set()).add(match.group(2))
      for literal in re.findall(r'"([^"\n]*)"', text):
        names = list(INTERPOLATION_RE.finditer(literal))
        marker = ROOT_GEN_DIR_RE.search(literal)
        if not names or not marker or marker.start() > names[-1].start():
          continue
        tail = literal[names[-1].end():]
        if not tail or '.' not in tail or '/' in tail:
          continue
        directory = literal[marker.end():names[-1].start()].strip('/')
        for value in values.get(names[-1].group(0).strip('${}'), ()):
          name = value.rsplit('/', 1)[-1]
          self.gen_paths.add('/'.join(part for part in (directory, name + tail)
                                      if part))
      # A template written for its callers (`generate_stubs`) writes into
      # *their* `${target_gen_dir}` and takes the file's subdirectory from a
      # path-valued `output_name`: `output_name = "pulse/pulse_stubs"` in
      # media/audio/BUILD.gn with `"${target_gen_dir}/${invoker.output_name}.h"`
      # in tools/generate_stubs/rules.gni is `gen/media/audio/pulse/
      # pulse_stubs.h`, included as `media/audio/pulse/pulse_stubs.h`.
      for literal in re.findall(r'"([^"\n]*)"', text):
        names = list(INTERPOLATION_RE.finditer(literal))
        marker = TARGET_GEN_DIR_RE.search(literal)
        if not names or not marker or marker.start() > names[-1].start():
          continue
        tail = literal[names[-1].end():]
        if not tail or '.' not in tail or '/' in tail:
          continue
        key = names[-1].group(0).strip('${}').replace('invoker.', '', 1)
        for value in values.get(key, ()):
          if '/' in value:
            self.gen_paths.add('/'.join(part for part in (rel_dir, value + tail)
                                        if part))
    return generated

  def _buildflag_headers(self):
    """The `<dir>/buildflags.h` files a `buildflag_header` target writes.

    `buildflags.h` is a generated name, but only where a target writes one.
    `ui/gfx/render_text_harfbuzz.cc` and `ui/gfx/harfbuzz_font_skia.h` came
    from a newer upstream revision that includes `ui/gfx/buildflags.h` for
    `USE_HARFRUST_GFX`, while this tree's `ui/gfx/BUILD.gn` still predates
    that flag: nothing writes the header, so restoring the include only moves
    the failure to `'ui/gfx/buildflags.h' file not found`.  A target names its
    file with `header` plus `header_dir` (the GN file's own directory when
    that is absent), and the include reaches it from the checkout root or
    through an `include_dirs` entry (`partition_alloc/buildflags.h`).
    """
    paths = set()
    for path in pathlib.Path(ROOT).rglob('BUILD.gn'):
      try:
        text = path.read_text(errors='replace')
      except OSError:
        continue
      if 'buildflag_header' not in text:
        continue
      rel = str(path.relative_to(ROOT))
      for match in re.finditer(r'buildflag_header\("[\w_]+"\)\s*\{', text):
        depth, index = 1, match.end()
        while index < len(text) and depth:
          if text[index] == '{':
            depth += 1
          elif text[index] == '}':
            depth -= 1
          index += 1
        body = text[match.end():index - 1]
        header = re.search(r'header\s*=\s*"([^"]+)"', body)
        if not header:
          continue
        directory = re.search(r'header_dir\s*=\s*"([^"]*)"', body)
        base = directory.group(1) if directory else os.path.dirname(rel)
        paths.add(os.path.normpath(os.path.join(base, header.group(1))))
    return paths

  @property
  def buildflag_paths(self):
    if self._buildflag_paths is None:
      self._buildflag_paths = self._buildflag_headers()
    return self._buildflag_paths

  def buildflag_header_generated(self, include):
    """True when a `buildflag_header` target writes this `buildflags.h`."""
    return any(path == include or path.endswith('/' + include)
               or include.endswith('/' + path)
               for path in self.buildflag_paths)

  def covered_by_deps(self, include):
    return any(include == d or include.startswith(d + '/')
               for d in self.deps_dirs)

  def resolves(self, source, include):
    if include in GENERATED_HEADERS:
      return True
    if (ROOT / include).is_file():
      return True
    if (ROOT / os.path.dirname(source) / include).is_file():
      return True
    basename = include.rsplit('/', 1)[-1]
    parent_dir = os.path.dirname(include) or '.'
    # partition_alloc/... resolves through an include_dir, not from the root.
    if any(p == include or p.endswith('/' + include)
           for p in self.by_basename.get(basename, ())):
      return True
    # A Rust header is generated for a listed `cxx_bindings` entry or by a
    # Crubit target, and for nothing else.  Treating every `.rs.h` as
    # generated restored `base/logging/rust_logger/lib.rs.h` from an older
    # oracle after this tree's `rust_logger/BUILD.gn` had dropped that binding
    # (`cxx_bindings = [ "print_rust_log.rs" ]` plus a `cpp_api_from_rust`
    # target), and the build stopped at `fatal error: 'lib.rs.h' file not
    # found`.
    if include.endswith('.rs.h') and not self.cxx_header_generated(include):
      return False
    if include in self.crubit_headers:
      return True
    if include.endswith('_jni.h'):
      jni = self.jni_header_generated(include)
      if jni is not None:
        return jni
    # A `buildflags.h` is generated only where a `buildflag_header` target
    # writes one, so the generated-name pattern is not evidence on its own.
    if basename == 'buildflags.h' and not self.buildflag_header_generated(include):
      return False
    if any(p.search(include) for p in GENERATED_PATTERNS):
      return True
    if self.covered_by_deps(include):
      return True
    # Written by this tree's build, whatever the extension: a `.inc` the i18n
    # subtag tables are built from lives only under `gen/`, and a header a
    # GN file spells out is written by the template that names it.
    if basename in self.gen_outputs:
      return True
    # Written by a rule in this directory: the build text holds the stem and
    # interpolates it into a name with this tail (`ui/gfx/x/xproto.h` from
    # `protos = [ "xproto", ... ]` and `"${proto}.h"`).
    for tail in self.generated.get(parent_dir, ((), ()))[1]:
      if basename.endswith(tail) and basename[:-len(tail)] in \
          self.generated[parent_dir][0]:
        return True
    # A file a rule writes outside its own directory, named whole in the GN
    # text (`$root_gen_dir/.../core/${probe_sink}.h`).
    if include in self.gen_paths:
      return True
    # Mojo writes one header per variant of a `.mojom` source it is handed
    # (`rect.test-mojom-blink.h` beside `rect.mojom`), and the source is a name
    # this directory's build text holds, or the source file sits right here
    # while the target that reads it is declared above; the variant suffixes
    # are the Mojo generator's, not anything the GN text spells out.
    mojom = MOJOM_VARIANT_RE.match(basename)
    if mojom:
      head = mojom.group(1)
      if head in self.generated.get(parent_dir, ((), ()))[0]:
        return True
      if any((ROOT / parent_dir / (head + suffix)).is_file()
             for suffix in ('.mojom', '.test-mojom')):
        return True
    # A generator in this directory writes it: the target's name plus the
    # template's suffix is the file name (style_variable_generator's
    # `cros_tokens` writes `cros_tokens_color_mappings.h`).
    dir_name, base = (include.rsplit('/', 1) if '/' in include
                      else ('', include))
    for target in self.dir_targets.get(dir_name, ()):
      if any(base == target + suffix for suffix in self.target_suffixes):
        return True
    # Reached through an `include_dirs` entry: the path is relative to that
    # entry's root.  A DEPS tree the checkout does not have yet (skia) is
    # checked in the oracle copy instead.
    for dirs in self.include_dir_roots:
      for include_dir in dirs:
        if os.path.isfile(os.path.join(include_dir[0], include_dir[1],
                                      include)):
          return True
    # The include's directory is not part of this checkout at all, so the
    # header comes from outside it: a DEPS tree (`include/core/SkTypes.h`), a
    # generated directory, or a system include path (`ubidiimp.h`).  A
    # directory that is here but lacks the file means this fork removed the
    # header, and then the include has to stay deleted.
    if base.endswith('.h'):
      stem = base[:-len('.h')]
      # A generator input named like the header exists, possibly in another
      # directory: blink writes `core/event_type_names.h` from
      # `core/events/event_type_names.json5` and `core/core_probes_inl.h`
      # from `core/probe/core_probes.json5`.
      if stem in self.generator_stems or (stem.endswith('_inl') and
                                          stem[:-len('_inl')]
                                          in self.generator_stems):
        return True
    parent = os.path.dirname(include)
    # This tree owns the include's directory, under whatever prefix, and does
    # not have the file: the fork really lacks that header, so an oracle newer
    # than this checkout listing it is describing its own code, not a line the
    # import stripped (`partition_alloc/untagged_addr.h`, main's replacement
    # for the `tagging.h` this tree actually has).
    if parent and parent in self.dir_suffixes:
      return False
    if not parent or not (ROOT / parent).exists():
      return True
    return False

  def cxx_header_generated(self, include):
    """Whether this tree's cxx bridge writes the header `include` names.

    `include` is a `something.rs.h`; the binding is the same path without
    `.h`.  The BUILD.gn nearest that binding lists it in `cxx_bindings` when
    the bridge generates the header, which is the case for every cxx binding
    this checkout still has.  A binding the checkout carries but no `cxx`
    list names is one the build moved out of the bridge, so its old header
    no longer exists to include.
    """
    binding = include[:-len('.h')]
    if not (ROOT / binding).is_file():
      # The Rust source is not in the checkout (a DEPS crate): there is
      # nothing here to check its header against.
      return True
    directory = os.path.dirname(binding)
    while True:
      bindings = self.cxx_bindings.get(directory)
      if bindings is not None:
        relative = (os.path.relpath(binding, directory) if directory
                    else binding)
        return relative in bindings
      if not directory:
        # No `cxx_bindings` anywhere above the binding: `cargo_crate` and
        # custom templates outside this tool's view, so assume it builds.
        return True
      directory = os.path.dirname(directory)

  def jni_header_generated(self, include):
    """Whether a `generate_jni` target in this tree writes `include`.

    The jni generator writes one header per java class it is handed, so a
    class with no java source in this checkout has no header either.  `None`
    when the target is not declared here (a DEPS tree, or `//chrome`, which
    is not here) **and** the class is unknown too: the caller then keeps its
    default answer rather than refusing something it cannot judge.
    """
    parts = include.split('/')
    if len(parts) < 3:
      return None
    name = parts[-1]
    for suffix in ('_shared_jni.h', '_jni.h'):
      if name.endswith(suffix):
        name = name[:-len(suffix)]
        break
    # A header for an inner class is written for its outer class.
    class_name = name.split('$', 1)[0]
    # Kotlin sources are handed to the same generator.
    if (class_name + '.java' in self.by_basename or
        class_name + '.kt' in self.by_basename):
      return True
    stems = self.jni_sources.get(('/'.join(parts[:-2]), parts[-2]))
    if stems is None:
      return None
    return class_name in stems


def candidates(all_files):
  for dirpath, dirnames, filenames in os.walk(ROOT):
    dirnames[:] = [d for d in dirnames if d not in SKIP_DIRS]
    for name in filenames:
      if not name.endswith(SOURCE_EXTS):
        continue
      path = pathlib.Path(dirpath, name)
      rel = path.relative_to(ROOT)
      if file_refused(str(rel)):
        continue
      if all_files:
        yield str(rel)
        continue
      if rel.parts[:4] == PA_SUBTREE.parts[:4]:
        yield str(rel)
        continue
      try:
        text = path.read_text(errors='replace')
      except OSError:
        continue
      match = INCLUDE_RE.search(text)
      if match and any(match.group(1).startswith(p) for p in PA_PREFIXES):
        yield str(rel)
      elif PA_REFERENCE_RE.search(text):
        yield str(rel)


def upstream_path(cache, rel):
  cached = pathlib.Path(cache, rel)
  if cached.is_file():
    return cached if cached.stat().st_size else None
  return None


def fetch_one(cache, rel, tag=None):
  target = pathlib.Path(cache, rel)
  if target.is_file():
    return rel, target.stat().st_size > 0
  try:
    target.parent.mkdir(parents=True, exist_ok=True)
    if tag:
      url = (UPSTREAM_TAG_URL.format(tag=tag)
             + urllib.request.quote(rel) + '?format=TEXT')
    else:
      url = UPSTREAM_URL + urllib.request.quote(rel)
    for attempt in range(3):
      try:
        with urllib.request.urlopen(url, timeout=30) as response:
          data = response.read()
        if tag:
          # gitiles serves file contents base64 encoded.
          data = base64.b64decode(data)
        target.write_bytes(data)
        return rel, True
      except urllib.error.HTTPError as err:
        if err.code == 404:
          target.write_bytes(b'')
          return rel, False
      except Exception:  # noqa: BLE001 - retried below, reported as missing
        pass
  except OSError:
    pass
  return rel, False


def body(lines):
  """The file without its include lines, i.e. what the import did not touch."""
  return [line for line in lines
          if not INCLUDE_RE.match(line) and not ANGLE_INCLUDE_RE.match(line)]


def fitting_oracles(local, oracles):
  """Every upstream copy whose non-include lines are close enough to trust."""
  local_body = body(local)
  fitting = []
  for label, lines in oracles:
    if not lines:
      continue
    ratio = difflib.SequenceMatcher(None, body(lines), local_body,
                                    autojunk=False).ratio()
    if ratio >= MIN_BODY_MATCH:
      fitting.append((label, lines, ratio))
  return fitting


SYMBOL_RE = re.compile(r'^[A-Za-z_][A-Za-z0-9_]*$')


def body_names_include(lines, include):
  """Whether the file's own non-include text names the header's basename.

  `skia/ext/rgba_to_yuva.h` declares `ConvertYUVAToRGBA(const SkYUVAPixmaps&,
  ...)` in text the import did not touch, so `SkYUVAPixmaps.h` is not an era
  difference no matter what an older copy of the file says: era 159 spells the
  same declaration with the older `const SkYUVAInfo&, ..., const
  std::vector<SkPixmap>&` parameters and so cannot corroborate a header only
  the newer body needs.  The identifier is in the file itself, which is
  evidence no oracle has to supply.

  Only a name shaped like a type or function counts, so a header called
  `types.h` or `params.h` is not "named" by prose that happens to spell the
  word, and a name too short to be distinctive is ignored.
  """
  stem = include.rsplit('/', 1)[-1].split('.')[0]
  if len(stem) < 4 or not SYMBOL_RE.match(stem):
    return False
  if not (any(char.isupper() for char in stem) or '_' in stem):
    return False
  return re.search(r'\b' + re.escape(stem) + r'\b',
                   '\n'.join(body(lines))) is not None


def includes_of(lines):
  return {match.group(1)
          for match in (INCLUDE_RE.match(line) for line in lines)
          if match}


def all_includes_of(lines):
  """Every header a file names, angled ones too (`<memory>`, `<hb.h>`)."""
  found = set()
  for line in lines:
    match = INCLUDE_RE.match(line) or ANGLE_NAME_RE.match(line)
    if match:
      found.add(match.group(1))
  return found


def macro_pairs(lines):
  """Every `#define M` / `#undef M` pair.

  Each pair is (define line, name, first line after the definition, undef
  line).  A pair is closed by the `#undef` of the same name, so a file that
  defines several lists in a row is read as one pair each, and a function-like
  macro (`#define IMPL_BCP47_LANGUAGE(tag) tag,`) is matched on its name alone.
  A `#define` body continued with `\\` is part of the definition, not a line
  the pair could close on.
  """
  pairs = []
  pending = None
  continued = False
  for index, line in enumerate(lines):
    if continued:
      continued = line.rstrip().endswith('\\')
      if not continued:
        pending = (pending[0], pending[1], index + 1)
      continue
    if pending is not None:
      undef = UNDEF_NAME_RE.match(line)
      if undef and undef.group(1) == pending[1]:
        pairs.append((pending[0], pending[1], pending[2], index))
        pending = None
        continue
    match = DEFINE_NAME_RE.match(line)
    if match:
      pending = (index, match.group(1), index + 1)
      continued = line.rstrip().endswith('\\')
  return pairs


def macro_expansion(lines, define_index, body_start):
  """The replacement text of a `#define`, joined across continuations.

  Comments are dropped: a documentation example writes its place-holder in
  one (`#  define XXH_NAMESPACE /* YOUR NAME HERE */`), and a macro that
  expands to nothing but a comment cannot stand in for a list of entries.
  """
  text = ''
  index = define_index
  while index < body_start:
    line = lines[index]
    continued = line.rstrip().endswith('\\')
    text += line.rstrip().rstrip('\\') + ' '
    index += 1
    if not continued:
      break
  match = DEFINE_NAME_RE.match(text)
  if not match:
    return ''
  replacement = re.sub(r'^\s*\([^)]*\)', '', text[match.end():], count=1)
  return COMMENT_SPAN_RE.sub('', replacement).strip()


def macro_body(lines, name):
  """The lines between the first `#define name` and its `#undef`."""
  for _, pair_name, body_start, undef_index in macro_pairs(lines):
    if pair_name == name:
      return lines[body_start:undef_index]
  return None


def empty_macro_blocks(lines):
  """The `#define`/`#undef` pairs that hold nothing at all.

  Both lines of an X-macro list are ordinary text to the import, and the
  include between them is not: `bcp47_known_subtags.h` lists its subtags from
  `bcp47_languages.inc`, which an `action` writes into `gen/`, so the include
  was unresolvable and went - leaving the `#define` and its `#undef` around an
  empty body.  The build then failed on the list being empty (`no matching
  function for call to 'MakeFixedFlatSet'`, `call to consteval function ... is
  not a constant expression`), naming neither the file nor the include.

  The macro has to expand to something for its list to be empty: a `#define`
  whose replacement is a comment is a documentation place-holder, not a list
  that lost its include.
  """
  empty = []
  for define_index, name, body_start, undef_index in macro_pairs(lines):
    held = [line for line in lines[body_start:undef_index]
            if line.strip() and not COMMENT_LINE_RE.match(line)]
    if held:
      continue
    if not macro_expansion(lines, define_index, body_start):
      continue
    empty.append((define_index, name, body_start, undef_index))
  return empty


def report_empty_macros(files, oracle_sources=None):
  """Name the X-macro lists the import emptied, and what belongs in them.

  The shape needs no oracle to be seen - a `#define` whose next useful line is
  its own `#undef` is worth explaining - but an oracle fitting the file says
  whether anything belongs between them, so a run with `--oracle-tree` reports
  the line to restore as well as the block that lost it, and says when upstream
  has nothing there either.
  """
  rows = []
  for rel in files:
    lines = oracle_lines(str(ROOT), rel)
    if lines is None:
      continue
    for index, name, _, _ in empty_macro_blocks(lines):
      wanted = []
      fitting = 0
      for _, root in oracle_sources or ():
        copy = oracle_lines(root, rel)
        if copy is None:
          continue
        ratio = difflib.SequenceMatcher(None, body(copy), body(lines),
                                        autojunk=False).ratio()
        if ratio < MIN_BODY_MATCH:
          continue
        fitting += 1
        held = macro_body(copy, name)
        if held is None:
          continue
        for include in sorted(includes_of(held)):
          if include not in wanted:
            wanted.append(include)
      rows.append((rel, index, name, wanted, fitting))
  restore = [row for row in rows if row[3]]
  print(f'empty #define/#undef blocks: {len(rows)} in '
        f'{len({row[0] for row in rows})} files '
        f'({len(restore)} with an include to restore)')
  for rel, index, name, wanted, fitting in rows:
    if wanted:
      note = 'restore ' + ', '.join(wanted)
    elif fitting:
      # Upstream pairs the `#define` with its `#undef` too, so the block is
      # the code's own shape, not an emptied list: `render_frame_impl.cc`
      # defines `STATIC_ASSERT_ENUM` that way and never expands it.
      note = f'{fitting} fitting oracle(s) have no line there either'
    else:
      note = 'no oracle copy fits this file, cannot say'
    print(f'  {rel}:{index + 1}: {name} - {note}')
  return 0


# Built once and shared with the pool's workers by fork, so the tree is walked
# and the GN files read once instead of once per process.
_TREE = None
# --common-only: restore only includes every copy of the file lists.
COMMON_ONLY = False


def _plan_task(item):
  global _TREE
  if _TREE is None:
    _TREE = Tree()
  rel, oracles = item
  return plan_file(rel, oracles, _TREE)


def plan_file(rel, oracles, tree):
  """Returns (file, [(local_index, lines)], oracle, skipped) for one file.

  An oracle is either (label, lines) or (label, tree_root); the latter is read
  here so a whole-tree run never holds every copy of every file in memory.
  """
  local_path = ROOT / rel
  if not local_path.is_file():
    return rel, [], '', [], 'missing'
  materialized = []
  for label, source in oracles:
    lines = oracle_lines(source, rel) if isinstance(source, str) else source
    if lines is not None:
      materialized.append((label, lines))
  oracles = materialized
  local = local_path.read_text(errors='replace').split('\n')
  fitting = fitting_oracles(local, oracles)
  if not fitting:
    # Every copy is older or otherwise unlike this file: any include the import
    # stripped from it is invisible, so this file is unverified, not clean.
    return rel, [], '', [], ('missing' if not oracles else 'stale')
  best = max(fitting, key=lambda row: row[2])
  upstream = best[1]
  # An include every fitting copy lists is not an era difference: each of
  # them describes this file and each still has the line.  This is the
  # stronger test, and it is what a region the checkout has edited needs,
  # because there the local side still holds text that this checkout wrote.
  common = (set.intersection(*(includes_of(lines) for _, lines, _ in fitting))
            if len(fitting) > 1 else set())
  # Filling a gap the import emptied needs less: the test is per line, not per
  # file, so a copy whose body has drifted past MIN_BODY_MATCH still witnesses
  # the lines it spells.  Tying corroboration to the whole file left 1,373
  # such lines in 600 files unproven because an unrelated part of the copy had
  # moved on (`ash/wm/native_cursor_manager_ash.cc` and its `SkColor.h`).  One
  # oracle's word is still not enough - `lib.rs.h` came from a tag whose own
  # build config stopped applying here - so a file with a single copy
  # corroborates nothing.  An empty copy is not a witness either: a stub proves
  # the fetch failed, not that the line is gone.
  witnesses = [lines for _, lines in oracles if lines]
  corroborated = (set.intersection(*(includes_of(lines) for lines in witnesses))
                  if len(witnesses) > 1 else set())
  present = {line.strip() for line in local}
  present_includes = includes_of(local)

  def include_copies(lines):
    counts = {}
    for line in lines:
      match = INCLUDE_RE.match(line)
      if match:
        counts[match.group(1)] = counts.get(match.group(1), 0) + 1
    return counts

  # The import only deletes, so a copy can hold more copies of one header than
  # the checkout does: `skia/ext/font_utils.cc` names
  # `SkFontScanner_Fontations.h` once per platform block, and the Linux block
  # lost its copy while the Android block kept one.  That is not a duplicate,
  # so a line may come back while the copy has a spare.  Counted by header,
  # not by line: the surviving copy usually carries a trailing `// IWYU
  # pragma: export`, and a comment is not a second include.
  copies_upstream = include_copies(upstream)
  copies_local = include_copies(local)
  copies_planned = {}
  # An include this file already has is normally refused as a duplicate, but a
  # `#define`/`#undef` pair that holds nothing proves the line was there: an
  # X-macro list header is included once per block that walks it
  # (`quic_test_flags_utils.cc` reads the same flags list in the saver, the
  # restorer and the checker), so the copy above is another block's line, not
  # this one's.  Inside such a pair the line is restored.
  reimportable = set()
  for _, _, body_start, undef_index in empty_macro_blocks(local):
    reimportable.update(range(body_start, undef_index + 1))

  items = []
  skipped = []
  for tag, i1, i2, j1, j2 in difflib.SequenceMatcher(
      None, upstream, local, autojunk=False).get_opcodes():
    if tag not in ('delete', 'replace'):
      continue
    removed = upstream[i1:i2]
    added = local[j1:j2]
    # The import only ever deleted lines.  A region whose local side still
    # holds text is a real edit to this checkout, so leave it alone - except
    # for an include that every copy lists and this file lacks.  A
    # renamed neighbour makes the whole block a replacement, and the stripped
    # line inside it then went unseen: `memory_pressure_level_proto.h` here
    # has `base/memory/memory_pressure_level.h` where era 159 has
    # `memory_pressure_listener.h`, and both eras list the
    # `base/tracing/protos/chrome_track_event.pbzero.h` after it, without
    # which the file cannot name `perfetto::protos::pbzero` at all.
    if any(line.strip() for line in added):
      for line in removed:
        match = INCLUDE_RE.match(line)
        if not match:
          continue
        include = match.group(1)
        if include not in common:
          continue
        spare = (copies_upstream.get(include, 0) -
                 copies_local.get(include, 0) -
                 copies_planned.get(include, 0))
        if (line.strip() in present or include in present_includes) and not (
            j1 + len(added) in reimportable or spare > 0):
          continue
        if target_refused(include):
          continue
        if not tree.resolves(rel, include):
          skipped.append((rel, include))
          continue
        present_includes.add(include)
        copies_planned[include] = copies_planned.get(include, 0) + 1
        items.append((j1 + len(added), [line]))
      continue
    # Restore the stripped includes one line at a time.  They are interleaved
    # with the blank and `#if` lines the import kept, so requiring the whole
    # region to be bare includes would skip most of them.  Each kept blank
    # line consumes one local blank, which holds upstream ordering.
    slot = 0
    for line in removed:
      match = INCLUDE_RE.match(line)
      if not match:
        if not line.strip():
          slot = min(slot + 1, len(added))
        continue
      include = match.group(1)
      if target_refused(include):
        continue
      # --common-only: an include one era has and the other does not cannot
      # be restored on evidence, so leave it out of the plan - unless the
      # file's own text names the header, which no copy can overrule.  A file
      # with a single copy has an empty `corroborated`, so it plans nothing
      # here on the copies' word alone.
      if COMMON_ONLY and include not in corroborated and not (
          body_names_include(local, include)):
        continue
      spare = (copies_upstream.get(include, 0) - copies_local.get(include, 0)
               - copies_planned.get(include, 0))
      if (line.strip() in present or include in present_includes) and not (
          j1 + slot in reimportable or spare > 0):
        continue
      if not tree.resolves(rel, include):
        skipped.append((rel, include))
        continue
      present_includes.add(include)
      copies_planned[include] = copies_planned.get(include, 0) + 1
      items.append((j1 + slot, [line]))
  return rel, items, best[0], skipped, 'ok'


def prune_plan(rel, oracle_roots):
  """Include lines this checkout has that a same-text oracle copy does not.

  The import only deleted lines, so an include the checkout holds and an
  oracle copy of the very same file lacks can only have come from an earlier
  repair: the older tag described a file this checkout did not take.  That is
  how `util/safe_math.h` came back into `third_party/ipcz`: era 159 has the
  header, main dropped it, the import took main's text, and restoring against
  era 159 alone made the build look for a file that is not in the tree.

  Only a copy whose non-include text is identical counts as evidence - a file
  with fork changes keeps every line, because nothing proves which revision
  its includes belong to.  Several identical copies must all lack the line.
  """
  local_path = ROOT / rel
  try:
    local = local_path.read_text(errors='replace').split('\n')
  except OSError:
    return rel, [], 'missing'
  local_body = body(local)
  copies = []
  for root in oracle_roots:
    lines = oracle_lines(root, rel)
    if lines is None or body(lines) != local_body:
      continue
    copies.append(all_includes_of(lines))
  if not copies:
    return rel, [], 'stale'
  kept = set.intersection(*copies)
  extra = all_includes_of(local) - kept
  # A copy that names the same header by another path is not evidence
  # against it.  Brotli in main writes `common/platform.h` where this tree
  # writes `../common/platform.h`; the header is the same one, reached through
  # a different include dir, and dropping it would lose the macros the file
  # uses.  The basename is what ties the two spellings together.
  respelled = {include for include in extra
               if any(include.rsplit('/', 1)[-1] == named.rsplit('/', 1)[-1]
                      for named in kept)}
  extra -= respelled
  if not extra:
    return rel, [], ('respelled' if respelled else 'ok')
  drop = []
  for index, line in enumerate(local):
    match = INCLUDE_RE.match(line) or ANGLE_NAME_RE.match(line)
    if not match or match.group(1) not in extra:
      continue
    if _header_only_this_tree_has(rel, match.group(1), oracle_roots):
      continue
    drop.append((index, line))
  return rel, drop, 'ok'


def _header_only_this_tree_has(rel, include, oracle_roots):
  """True when the include names a header this tree has and the copy's tree
  does not - so the copy is a different revision of a vendored tree, not this
  file's revision.

  Brotli here is older than main's: this tree has `state.h` and
  `static_init.h`, main renamed them to `enc_state.h` and
  `enc_static_init.h`, and the file bodies agree either way.  Dropping the
  include because main's copy spells the revision differently would take away
  a header this tree still compiles against.  A generated header is never
  counted: main generates it too, so its absence from the oracle tree says
  nothing.
  """
  if include.startswith('gen/') or '/gen/' in include or 'grit/' in include:
    return False
  if include.endswith(('.pb.h', '.pbzero.h', '.mojom.h', '.rs.h', '_jni.h',
                       '.inc', 'buildflags.h', 'build_config.h')):
    return False
  candidates = [os.path.normpath(os.path.join(os.path.dirname(rel), include)),
                os.path.normpath(include)]
  if not any(pathlib.Path(ROOT, c).is_file() for c in candidates):
    return False
  return not any(pathlib.Path(root, path).is_file()
                 for root in oracle_roots for path in candidates)


def _prune_task(item):
  rel, oracle_roots = item
  return prune_plan(rel, oracle_roots)


def oracle_lines(tree_root, rel):
  path = pathlib.Path(tree_root, rel)
  if not path.is_file():
    return None
  try:
    return path.read_text(errors='replace').split('\n')
  except OSError:
    return None


def report_oracle_coverage(oracle_root):
  """Name the top-level directories the oracle tree covers incompletely.

  A cut-short download still unpacks without an error, so a truncated archive
  silently lowers coverage: the import looks repaired while a whole directory
  was never compared.  `base` held 521 of this checkout's 4314 files, and
  `base/debug/dwarf_line_no.cc` kept failing on `raw_ptr` because its oracle
  copy was never there.  Anything far below the checkout's own count has to be
  fetched again.
  """
  root = pathlib.Path(oracle_root)
  try:
    names = sorted(entry.name for entry in root.iterdir() if entry.is_dir())
  except OSError:
    return
  for name in names:
    have = sum(1 for path in (root / name).rglob('*') if path.is_file())
    here = 0
    for _, dirnames, filenames in os.walk(ROOT / name):
      dirnames[:] = [d for d in dirnames if d not in SKIP_DIRS]
      here += len(filenames)
    if here and have < 0.9 * here:
      print(f'oracle coverage {name}: {have} of {here} files in the checkout, '
            f'archive looks truncated - fetch it again', flush=True)


def verify_generated_includes():
  """Report generated includes this tree's build rules cannot write.

  Every such include is a `fatal error: ... file not found` waiting for the
  build to reach that file, and a tree-wide run of the tool never sees one
  that is already in place: it only plans lines that are missing.  This pass
  reads the includes that are there and asks the build files: `cxx_bindings`
  for `.rs.h`, `generate_jni` sources for `_jni.h`.
  """
  tree = Tree()
  print(f'Crubit headers this tree generates: {len(tree.crubit_headers)}')
  for include in sorted(tree.crubit_headers):
    print(f'  {include}')
  rust_checked = jni_checked = 0
  bad = []
  for dirpath, dirnames, filenames in os.walk(ROOT):
    dirnames[:] = [d for d in dirnames if d not in SKIP_DIRS]
    for name in filenames:
      if not name.endswith(SOURCE_EXTS):
        continue
      path = pathlib.Path(dirpath, name)
      rel = str(path.relative_to(ROOT))
      if file_refused(rel):
        continue
      try:
        text = path.read_text(errors='replace')
      except OSError:
        continue
      for line in text.split('\n'):
        match = INCLUDE_RE.match(line)
        if not match:
          continue
        include = match.group(1)
        if include.endswith('.rs.h'):
          rust_checked += 1
          if not tree.cxx_header_generated(include):
            bad.append((rel, include, 'no cxx_bindings entry'))
        elif include.endswith('_jni.h'):
          jni_checked += 1
          if tree.jni_header_generated(include) is False:
            bad.append((rel, include, 'no java source'))
  print(f'generated includes checked: {rust_checked} .rs.h, {jni_checked} '
        f'_jni.h; not generated here: {len(bad)}')
  for rel, include, why in bad:
    print(f'  {rel}: {include}  ({why})')
  return 1 if bad else 0


def report_divergence(files, oracle_sources):
  """Name includes that two oracles fitting this file disagree about.

  Both copies describe a body this checkout has, but only one lists an
  include, so the checkout sat between them and only its own build file says
  which is real.  `base/logging.cc` was restored from era 159's
  `rust_logger/lib.rs.h` while main - whose `rust_logger/BUILD.gn` this
  checkout has byte for byte - includes `rust_logger/rust_logger.h`, and the
  restored line failed the build.

  Both directions matter: an include only the newer oracle has is one the
  import stripped and no restore could see, and an include only the older
  oracle has *and the checkout already carries* is a restore that picked the
  wrong era.  Each line is therefore marked `absent` or `present` here.
  """
  if len(oracle_sources) < 2:
    print('divergence: needs two --oracle-tree values')
    return 0
  differing = []
  for rel in files:
    local = oracle_lines(str(ROOT), rel)
    if local is None:
      continue
    local_includes = {match.group(1)
                      for match in (INCLUDE_RE.match(line) for line in local)
                      if match}
    fitting = []
    for label, root in oracle_sources:
      lines = oracle_lines(root, rel)
      if lines is None:
        continue
      ratio = difflib.SequenceMatcher(None, body(lines), body(local),
                                      autojunk=False).ratio()
      if ratio >= MIN_BODY_MATCH:
        fitting.append((label, lines))
    if len(fitting) < 2:
      continue
    include_sets = {}
    for label, lines in fitting:
      include_sets[label] = {match.group(1)
                              for match in (INCLUDE_RE.match(line)
                                            for line in lines)
                              if match}
    labels = list(include_sets)
    for index, first in enumerate(labels):
      for second in labels[index + 1:]:
        only_first = include_sets[first] - include_sets[second]
        only_second = include_sets[second] - include_sets[first]
        for side, only in ((first, only_first), (second, only_second)):
          for include in sorted(only):
            generated = any(p.search(include) for p in GENERATED_PATTERNS)
            here = 'present' if include in local_includes else 'absent'
            differing.append((rel, side, include, generated, here))
  generated_count = sum(1 for row in differing if row[3])
  present = sum(1 for row in differing if row[4] == 'present')
  print(f'divergent includes: {len(differing)} in '
        f'{len({row[0] for row in differing})} files '
        f'({generated_count} generated headers; {present} already in the '
        f'checkout, i.e. a restore that picked one era)')
  for rel, side, include, generated, here in differing:
    note = '  (generated header)' if generated else ''
    print(f'  {rel}: only {side} has {include}  ({here}){note}')
  return 0


def main():
  global _TREE
  parser = argparse.ArgumentParser(description=__doc__)
  parser.add_argument('--apply', action='store_true',
                      help='write the restored lines (default: report only)')
  parser.add_argument('--check', action='store_true',
                      help='report what would be restored (the default)')
  parser.add_argument('--cache', default=default_cache(),
                      help='directory holding upstream copies of the files')
  parser.add_argument('--tag', action='append', default=[],
                      help='also compare against an upstream release tag, e.g. '
                           'the one this checkout was cut from; per file the '
                           'closest copy wins. Each tag caches in '
                           '<cache>_<tag>.')
  parser.add_argument('--oracle-tree', action='append', default=[],
                      help='read the upstream copies from a local tree with '
                           'this checkout\'s layout instead of downloading '
                           'them (repeatable; nothing is fetched when given)')
  parser.add_argument('--all-files', action='store_true',
                      help='consider every source file, not only the ones that '
                           'mention PartitionAlloc')
  parser.add_argument('--ext', action='append', default=[],
                      help='only consider files with this extension, e.g. '
                           '--ext .c (repeatable)')
  parser.add_argument('--subtree', action='append', default=[],
                      help='only consider files under this path (repeatable)')
  parser.add_argument('--jobs', type=int, default=8)
  parser.add_argument('--report-skipped', type=int, default=10,
                      help='how many unresolved includes to name per run')
  parser.add_argument('--report-missing-oracle', type=int, default=5,
                      help='how many files with no oracle copy to name per run')
  parser.add_argument('--verify-generated', action='store_true',
                      help='check every generated include (`.rs.h`, '
                           '`_jni.h`) against the build files that write '
                           'it (no oracle needed)')
  parser.add_argument('--report-divergent', action='store_true',
                      help='name includes two oracles that both fit a file '
                           'disagree about; needs two --oracle-tree values')
  parser.add_argument('--report-xmacro', action='store_true',
                      help='name `#define`/`#undef` pairs that hold nothing: '
                           'the X-macro list\'s include was stripped between '
                           'them (needs no oracle to be seen, but names the '
                           'include when one is given)')
  parser.add_argument('--common-only', action='store_true',
                      help='restore only includes that two or more oracles '
                           'fitting the file all list, so a line one era has '
                           'and the other does not is left alone')
  parser.add_argument('--prune-extra', action='store_true',
                      help='the other direction: drop includes this checkout '
                           'has but a copy of the same file, with identical '
                           'non-include text, does not - lines an earlier '
                           'restore took from a file this tree did not use')
  args = parser.parse_args()
  global COMMON_ONLY
  COMMON_ONLY = args.common_only

  if args.verify_generated:
    return verify_generated_includes()

  # The X-macro check only reads files, so it is worth running over all of
  # them even when the restore passes are limited to PartitionAlloc's files.
  files = sorted(set(candidates(args.all_files or args.report_xmacro)))
  if args.ext:
    wanted = {e if e.startswith('.') else '.' + e for e in args.ext}
    files = [f for f in files if os.path.splitext(f)[1] in wanted]
  if args.subtree:
    files = [f for f in files if any(f.startswith(s) for s in args.subtree)]
  print(f'candidates: {len(files)}')

  # One oracle per upstream source; `main` is the first, so a file keeps using
  # it unless an older tag is a better match for this checkout's text.
  oracles = {rel: [] for rel in files}
  if args.oracle_tree:
    oracle_sources = [(os.path.basename(os.path.normpath(root)), root)
                      for root in args.oracle_tree]
    for root in args.oracle_tree:
      report_oracle_coverage(root)
  else:
    oracle_sources = None
    args.tag = list(args.tag)
    missing = []
    for tag in [None] + list(args.tag):
      label = tag or 'main'
      cache = ROOT / (args.cache if tag is None else f'{args.cache}_{tag}')
      with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        fetched = list(pool.map(lambda rel: fetch_one(cache, rel, tag), files))
      missing = [rel for rel, ok in fetched if not ok]
      print(f'upstream copies ({label}): {len(files) - len(missing)}'
            f' (missing {len(missing)})')
      for rel, ok in fetched:
        if ok:
          copy = pathlib.Path(cache, rel)
          oracles[rel].append(
              (label, copy.read_text(errors='replace').split('\n')))

  if args.report_xmacro:
    return report_empty_macros(files, oracle_sources)

  if args.report_divergent:
    if oracle_sources is None:
      print('divergence: needs two --oracle-tree values')
      return 1
    return report_divergence(files, oracle_sources)

  if args.prune_extra:
    if oracle_sources is None:
      print('prune: needs --oracle-tree for the newer source to compare to')
      return 1
    roots = [root for _, root in oracle_sources]
    todo = [(rel, roots) for rel in files]
    with concurrent.futures.ProcessPoolExecutor(args.jobs) as pool:
      results = list(pool.map(_prune_task, todo, chunksize=16))
    plans = {rel: drop for rel, drop, status in results if drop}
    unproven = [rel for rel, _, status in results if status == 'stale']
    respelled = [rel for rel, _, status in results if status == 'respelled']
    total = sum(len(drop) for drop in plans.values())
    print(f'files with an include the copy lacks: {len(plans)}  '
          f'includes: {total}')
    if respelled:
      print(f'files where the copy names a header by another path, left '
            f'alone: {len(respelled)}')
    for rel in list(plans)[:10]:
      for index, line in plans[rel][:3]:
        print(f'  {rel}:{index + 1}: {line}')
    if unproven:
      print(f'files no copy proves either way (fork edits, or no copy): '
            f'{len(unproven)}')
    if not args.apply:
      return 0
    for rel, drop in plans.items():
      path = ROOT / rel
      lines = path.read_text(errors='replace').split('\n')
      for index in sorted((i for i, _ in drop), reverse=True):
        del lines[index]
      path.write_text('\n'.join(lines))
    print(f'pruned {total} includes in {len(plans)} files')
    return 0

  plans = {}
  chosen = {}
  skipped = []
  results = []
  if oracle_sources is not None:
    todo = [(rel, oracle_sources) for rel in files]
  else:
    todo = [(rel, oracles[rel]) for rel in files if oracles[rel]]
  tree = Tree([root for _, root in oracle_sources] if oracle_sources else [])
  if args.jobs > 1 and len(todo) > 200:
    # Forking workers inherit this, so the tree is indexed once.
    _TREE = tree
    with concurrent.futures.ProcessPoolExecutor(args.jobs) as pool:
      for count, result in enumerate(
          pool.map(_plan_task, todo, chunksize=16), 1):
        results.append(result)
        if count % 2000 == 0:
          print(f'  planned {count}/{len(todo)}', flush=True)
  else:
    results = [plan_file(rel, orc, tree) for rel, orc in todo]
  with_oracle = sum(1 for result in results if result[2])
  print(f'files with an oracle copy: {with_oracle} of {len(files)}')
  no_oracle = [rel for rel, _, _, _, status in results if status == 'missing']
  if no_oracle:
    print(f'files with no oracle copy: {len(no_oracle)}')
    for rel in no_oracle[:args.report_missing_oracle]:
      print(f'  {rel}')
  stale = [rel for rel, _, _, _, status in results if status == 'stale']
  if stale:
    print(f'files whose every oracle copy is too old to compare: {len(stale)}'
          f' (a newer oracle for their directory is what makes the lines the'
          f' import stripped from them visible at all)')
    for rel in stale[:args.report_missing_oracle]:
      print(f'  {rel}')
  for rel, items, oracle, unresolved, _ in results:
    if items:
      plans[rel] = items
      chosen[rel] = oracle
    skipped.extend(unresolved)

  total = sum(len(b) for items in plans.values() for _, b in items)
  print(f'files needing restore: {len(plans)}  includes: {total}')
  for rel in list(plans)[:5]:
    for index, block in plans[rel][:3]:
      print(f'  {rel}:{index + 1}: {len(block)} line(s), e.g. {block[0]}'
            f'  [oracle: {chosen[rel]}]')

  # Say what was left out and why, so a skipped include is visible instead of
  # waiting to become the next build error.
  if skipped:
    print(f'skipped (target does not resolve here): {len(skipped)}')
    for rel, include in skipped[:args.report_skipped]:
      print(f'  {rel}: {include}')

  if not args.apply:
    return 0

  for rel, items in plans.items():
    path = ROOT / rel
    lines = path.read_text(errors='replace').split('\n')
    grouped = {}
    for index, block in items:
      grouped.setdefault(index, []).extend(block)
    for index in sorted(grouped, reverse=True):
      lines[index:index] = grouped[index]
    path.write_text('\n'.join(lines))
  print(f'restored {total} includes in {len(plans)} files')
  return 0


if __name__ == '__main__':
  sys.exit(main())
