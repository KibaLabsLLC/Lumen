#!/usr/bin/env python3
"""Find every V8 reference that an LDE build loads.

LDE does not use JavaScript, so it must not need V8: not in its dependency
graph, not in a gn file that `gn gen` reads, and not in the files DEPS fetches.
This script checks the first two. It reads the BUILD.gn files itself, because
the package build has no gn here.

It starts from the files gn always reads for an LDE build and follows every
`import()`:

  - `.gn` (the dotfile gn reads first),
  - `//BUILD.gn` (the root file, which gn always reads),
  - every BUILD.gn that declares a target in the closure of `//lumen:lde`.

A file is a hit when it imports a path under `//v8/` or names a label under
`//v8` (a dep, a config, a visibility entry), because gn stops on either once
the V8 directory is gone.

Usage:
  python3 tools/lumen/v8_sweep.py            # the LDE build
  python3 tools/lumen/v8_sweep.py //ui/views:v # another root label
"""

import os
import re
import sys
from collections import deque

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import testonly_sweep  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__))))

IMPORT_RE = re.compile(r'import\("([^"]+)"\)')
LABEL_RE = re.compile(r'"(//v8[^"]*)"')


def rel(path):
  return os.path.relpath(path, ROOT).replace(os.sep, "/")


def to_path(label):
  """Turns //dir:name or //dir/file.gni into a file path under the root."""
  return os.path.join(ROOT, label[2:])


def read(path):
  try:
    with open(path, encoding="utf-8", errors="replace") as f:
      return f.read()
  except OSError:
    return None


def closure_files(root_label):
  """The BUILD.gn files that declare a target the build of |root_label| uses."""
  targets = {}
  for path in testonly_sweep.all_build_files():
    for target in testonly_sweep.parse_file(path):
      if "$" in target.label or target.label in targets:
        continue
      targets[target.label] = target

  if root_label not in targets:
    sys.stderr.write("root %s not found\n" % root_label)
    return []

  roots = [root_label] + [r for r in testonly_sweep.EXTRA_ROOTS if r in targets]
  seen = set(roots)
  queue = deque(roots)
  while queue:
    current = queue.popleft()
    target = targets.get(current)
    if not target:
      continue
    for label, _kind, _cond in target.deps:
      nxt = testonly_sweep.resolve(label, current.rsplit(":", 1)[0])
      if not nxt or "$" in nxt or nxt not in targets or nxt in seen:
        continue
      seen.add(nxt)
      queue.append(nxt)
  return sorted(set(targets[label].path for label in seen))


def main():
  root_label = next((a for a in sys.argv[1:] if a.startswith("//")),
                    "//lumen:lde")

  start = [os.path.join(ROOT, ".gn"), os.path.join(ROOT, "BUILD.gn")]
  start += closure_files(root_label)

  visited = set()
  queue = deque(start)
  imports_of = {}   # file -> [imported files]
  hits = []         # (file, line, text)
  dynamic = set()

  while queue:
    path = queue.popleft()
    if path in visited:
      continue
    visited.add(path)
    text = read(path)
    if text is None:
      continue

    for number, line in enumerate(text.splitlines(), 1):
      if "v8" not in line:
        continue
      for label in LABEL_RE.findall(line):
        hits.append((path, number, label))
      if "/v8/" in line and "import(" in line:
        hits.append((path, number, line.strip()))

    for imported in IMPORT_RE.findall(text):
      if "$" in imported:
        dynamic.add((path, imported))
        continue
      if imported.startswith("//v8/"):
        # Counted above as a hit; do not follow it.
        continue
      target = to_path(imported)
      if os.path.exists(target) or os.path.exists(target + ".gn"):
        imports_of.setdefault(path, []).append(target)
        queue.append(target)

  print("read %d gn files for %s" % (len(visited), root_label))
  if dynamic:
    print("imports this script cannot resolve: %d" % len(dynamic))
    for path, imported in sorted(dynamic)[:10]:
      print("  %s: import(%s)" % (rel(path), imported))
  if not hits:
    print("no //v8 reference in the files an LDE build loads")
    return 0

  print("")
  print("//v8 references in loaded files: %d" % len(hits))
  for path, number, text in sorted(hits):
    print("  %s:%d  %s" % (rel(path), number, text))
  return 1


if __name__ == "__main__":
  sys.exit(main())
