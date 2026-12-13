#!/usr/bin/env python3
"""Find V8 build arguments an LDE build reads but no loaded file defines.

Removing //v8 removed the arguments declared in //v8/gni/v8.gni
(v8_use_external_startup_data, v8_enable_webassembly, use_v8_context_snapshot,
and so on). gn stops with "Undefined identifier" on the first read of one, so a
read that no loaded file defines is a build that cannot start.

This script reads the same files as tools/lumen/v8_sweep.py — `.gn`,
`//BUILD.gn`, every BUILD.gn that declares a target in the closure of a root
label, and every file those import — and reports each read of an identifier
that no file in that set defines.

Usage:
  python3 tools/lumen/v8_args_sweep.py            # the LDE build
  python3 tools/lumen/v8_args_sweep.py //ui/views:v
"""

import os
import re
import sys
from collections import deque

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import v8_sweep  # noqa: E402

ROOT = v8_sweep.ROOT

# Names that //v8's gni files declared, plus the snapshot arguments gn files
# read from each other.
IDENT = (r'(?<![\w.$])('
         r'v8_[A-Za-z0-9_]+'
         r'|use_v8_context_snapshot'
         r'|include_both_v8_snapshots'
         r'|v8_context_snapshot_filename'
         r')\b')
IDENT_RE = re.compile(IDENT)
ASSIGN_RE = re.compile(r'\s*\+?=(?!=)')


def code_only(text):
  """Drops comments and the contents of strings, so only code is left."""
  text = re.sub(r'"(?:\\.|[^"\\])*"', '""', text)
  return re.sub(r'#[^\n]*', '', text)


def scan(text):
  """Returns (reads, defines) as {identifier: [(line, text)]}."""
  reads = {}
  defines = {}
  code = code_only(text)
  lines = text.splitlines()
  code_lines = code.splitlines()
  for index, line in enumerate(code_lines):
    for match in IDENT_RE.finditer(line):
      name = match.group(1)
      if ASSIGN_RE.match(line[match.end():]):
        defines.setdefault(name, []).append(
            (index + 1, lines[index].strip() if index < len(lines) else ""))
      else:
        reads.setdefault(name, []).append(
            (index + 1, lines[index].strip() if index < len(lines) else ""))
  return reads, defines


def loaded_files(root_label):
  """The gn files an LDE build of |root_label| loads."""
  start = [os.path.join(ROOT, ".gn"), os.path.join(ROOT, "BUILD.gn")]
  start += v8_sweep.closure_files(root_label)
  visited = set()
  dynamic = []
  queue = deque(start)
  while queue:
    path = queue.popleft()
    if path in visited:
      continue
    visited.add(path)
    text = v8_sweep.read(path)
    if text is None:
      continue
    for imported in v8_sweep.IMPORT_RE.findall(text):
      if "$" in imported:
        dynamic.append((path, imported))
        continue
      target = v8_sweep.to_path(imported)
      if os.path.exists(target) or os.path.exists(target + ".gn"):
        queue.append(target)
  return sorted(visited), dynamic


def main():
  root_label = next((a for a in sys.argv[1:] if a.startswith("//")),
                    "//lumen:lde")
  files, dynamic = loaded_files(root_label)

  defines = {}
  per_file = {}
  for path in files:
    text = v8_sweep.read(path)
    if text is None:
      continue
    reads, defs = scan(text)
    per_file[path] = reads
    for name, places in defs.items():
      defines.setdefault(name, []).append((path, places))

  unbound = []
  for path in files:
    for name, places in per_file.get(path, {}).items():
      if name not in defines:
        for line, text in places:
          unbound.append((path, line, name, text))

  print("read %d gn files for %s" % (len(files), root_label))
  if dynamic:
    print("imports this script cannot resolve: %d" % len(dynamic))
    for path, imported in dynamic[:10]:
      print("  %s: import(%s)" % (v8_sweep.rel(path), imported))
  if not unbound:
    print("no unbound v8_* identifier in the files an LDE build loads")
    return 0

  print("")
  print("reads with no definition in the loaded files: %d" % len(unbound))
  for path, line, name, text in unbound:
    print("  %s:%d  %s  %s" % (v8_sweep.rel(path), line, name, text))
  return 1


if __name__ == "__main__":
  sys.exit(main())
