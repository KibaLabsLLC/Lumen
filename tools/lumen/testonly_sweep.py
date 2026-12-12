#!/usr/bin/env python3
"""Find testonly targets in the dependency closure of a GN label.

The package build runs gn on the KibaOS tree, and gn refuses an edge from a
production target to a test-only target:

    ERROR at //lumen/BUILD.gn:232:1: Test-only dependency not allowed.

There is no gn and no ninja in the workspace that runs this sweep, so this
script reads the BUILD.gn files itself. It over-approximates: every `deps`,
`public_deps` and `data_deps` entry in every branch of an `if` is treated as
taken, so the result is a superset of what gn resolves for the chromeos
target. Each hit is printed with a path from the root label, so the real edge
can be read in the BUILD.gn file and judged.

Usage:
  python3 tools/lumen/testonly_sweep.py //lumen:lde
  python3 tools/lumen/testonly_sweep.py //lumen:lde --edges   # every edge
"""

import os
import re
import sys
from collections import deque

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))

# Target types declared by gn itself. Any other `word("name") {` is a template
# call (wayland_protocol, grit, mojom, ...); its body has the same shape, so it
# is parsed the same way.
GN_TARGETS = {
    "action",
    "action_foreach",
    "bundle_data",
    "component",
    "copy",
    "create_bundle",
    "executable",
    "generated_file",
    "group",
    "loadable_module",
    "rust_library",
    "shared_library",
    "source_set",
    "static_library",
}

DEP_KEYS = ("deps", "public_deps", "data_deps", "all_dependent_configs")
# ChromeOS wraps tests in templates (test, cc_test, service_test, ...), and
# //testing/test.gni sets testonly = true inside those.
def is_test_kind(kind):
    if kind in ("test", "junit", "benchmark", "test_suite", "instrumentation_test"):
        return True
    # cc_test, service_test, java_test, junit_tests, apk_test, ...
    return "test" in kind.split("_") or kind.endswith("_tests")


# Keywords that look like `word(expr) {` but do not declare a target.
KEYWORDS = {
    "if",
    "else",
    "foreach",
    "template",
    "declare_args",
    "import",
    "assert",
    "not_needed",
    "defined",
}
SKIP_DIRS = {
    "third_party/material_web_components",
    "third_party/blink/web_tests",
    "third_party/depot_tools",
}

# Built by //ui/ozone:platform through the `ozone_platform_deps` variable.
EXTRA_ROOTS = [
    "//ui/ozone/platform/wayland:wayland",
    "//ui/ozone/platform/x11:x11",
    "//ui/ozone/platform/drm:gbm",
]

TOKEN_RE = re.compile(
    r"""
    (?P<ws>\s+)
  | (?P<comment>\#[^\n]*)
  | (?P<string>"(?:\\.|[^"\\])*")
  | (?P<ident>[A-Za-z0-9_./$\-]+)
  | (?P<punct>\+=|-=|==|!=|<=|>=|&&|\|\||[()\[\]{},=<>!&|+\-*])
""",
    re.VERBOSE,
)


def tokens(text):
    """Yield (kind, value) tokens, comments dropped."""
    pos = 0
    n = len(text)
    while pos < n:
        m = TOKEN_RE.match(text, pos)
        if not m:
            pos += 1
            continue
        pos = m.end()
        kind = m.lastgroup
        if kind in ("ws", "comment"):
            continue
        yield kind, m.group()


class Target:
    __slots__ = ("label", "path", "line", "testonly", "deps", "cond", "kind")

    def __init__(self, path, label, line, kind):
        self.path = path
        self.label = label
        self.line = line
        self.kind = kind
        self.testonly = False
        self.deps = []  # (label, edge kind, condition text)
        self.cond = ""


def parse_file(path):
    """Return the targets a BUILD.gn declares."""
    try:
        text = open(path, encoding="utf-8", errors="replace").read()
    except OSError:
        return []
    toks = list(tokens(text))
    dir_label = "//" + os.path.relpath(os.path.dirname(path), ROOT).replace(os.sep, "/")
    if dir_label.endswith("/."):
        dir_label = dir_label[:-2]

    out = []
    # Stack of (kind, payload): kind is "target", "if" or "block".
    stack = []
    i = 0
    n = len(toks)
    while i < n:
        k, v = toks[i]
        if k == "ident" and v in ("if", "else", "foreach", "template", "declare_args", "import", "assert"):
            pass
        if (
            k == "ident"
            and v not in KEYWORDS
            and i + 3 < n
            and toks[i + 1] == ("punct", "(")
        ):
            # word("name") or word(expr) followed by "{" starts a target.
            j = i + 2
            args = []
            depth = 1
            while j < n and depth:
                kk, vv = toks[j]
                if kk == "punct" and vv == "(":
                    depth += 1
                elif kk == "punct" and vv == ")":
                    depth -= 1
                    if depth == 0:
                        break
                args.append((kk, vv))
                j += 1
            after = j + 1
            if after < n and toks[after] == ("punct", "{"):
                # target("component", "cpp") names the target "cpp";
                # every other call names it with its first string argument.
                strings = [a[1].strip('"') for a in args if a[0] == "string"]
                if v == "target" and len(strings) >= 2:
                    name = strings[1]
                elif strings:
                    name = strings[0]
                else:
                    name = "".join(a[1] for a in args)
                label = dir_label + ":" + name
                line = text.count("\n", 0, sum(len(t[1]) for t in toks[:i])) + 1
                t = Target(path, label, line, v)
                if is_test_kind(v):
                    # testing/test.gni sets testonly inside these templates.
                    t.testonly = True
                out.append(t)
                stack.append(("target", t))
                i = after + 1
                continue
        if k == "ident" and v == "if" and i + 1 < n and toks[i + 1] == ("punct", "("):
            j = i + 2
            depth = 1
            cond = []
            while j < n and depth:
                kk, vv = toks[j]
                if kk == "punct" and vv == "(":
                    depth += 1
                elif kk == "punct" and vv == ")":
                    depth -= 1
                    if depth == 0:
                        break
                cond.append(vv)
                j += 1
            if j + 1 < n and toks[j + 1] == ("punct", "{"):
                stack.append(("if", " ".join(cond)))
                i = j + 2
                continue
        if k == "punct" and v == "{":
            stack.append(("block", None))
            i += 1
            continue
        if k == "punct" and v == "}":
            # An else branch follows: keep the same condition context.
            if stack:
                stack.pop()
            i += 1
            continue
        # Assignment inside a target?
        cur = next((s[1] for s in reversed(stack) if s[0] == "target"), None)
        if cur is not None and k == "ident" and v not in ("if", "else", "foreach"):
            op = None
            if i + 1 < n and toks[i + 1][0] == "punct" and toks[i + 1][1] in ("=", "+="):
                op = toks[i + 1][1]
            if op:
                j = i + 2
                depth = 0
                vals = []
                while j < n:
                    kk, vv = toks[j]
                    if kk == "punct" and vv in "( [":
                        depth += 1
                    elif kk == "punct" and vv in ") ]":
                        depth -= 1
                    elif depth == 0 and kk == "punct" and vv == "}":
                        break
                    elif (
                        depth == 0
                        and kk == "ident"
                        and j + 1 < n
                        and toks[j + 1][0] == "punct"
                        and toks[j + 1][1] in ("=", "+=")
                    ):
                        # The next assignment starts: this value list ended.
                        break
                    elif depth == 0 and kk == "ident" and vv in (
                        "if",
                        "foreach",
                        "testonly",
                    ):
                        break
                    elif depth == 0 and kk == "punct" and vv == "}":
                        break
                    vals.append((kk, vv))
                    j += 1
                conds = " && ".join(s[1] for s in stack if s[0] == "if")
                if v == "testonly":
                    if any(vv == "true" for _, vv in vals):
                        cur.testonly = True
                elif v in DEP_KEYS:
                    for kk, vv in vals:
                        if kk != "string":
                            continue
                        s = vv.strip('"')
                        if s.startswith(":") or s.startswith("//"):
                            cur.deps.append((s, v, conds))
                i = j
                continue
        i += 1
    return out


def all_build_files():
    for dirpath, dirnames, filenames in os.walk(ROOT):
        rel = os.path.relpath(dirpath, ROOT).replace(os.sep, "/")
        if any(rel == d or rel.startswith(d + "/") for d in SKIP_DIRS):
            dirnames[:] = []
            continue
        dirnames[:] = [
            d
            for d in dirnames
            if d not in (".git", "out", "node_modules", ".cipd_bin", "third_party/depot_tools")
        ]
        for f in filenames:
            if f == "BUILD.gn":
                yield os.path.join(dirpath, f)


def resolve(label, from_dir):
    """Turn a dep string into a canonical //dir:name label."""
    if label.startswith(":"):
        return from_dir + label
    if not label.startswith("//"):
        # //ui/ozone/BUILD.gn uses "platform/wayland" in ozone_platform_deps: a
        # path relative to the current build file.
        if "/" not in label or " " in label:
            return None
        rel = from_dir[2:] + "/" + label
        return "//" + rel + ":" + rel.rsplit("/", 1)[-1]
    body = label[2:].strip("/")
    if not body:
        return None
    # "//foo:bar(//build/toolchain:host)" -> "//foo:bar"
    paren = body.find("(")
    if paren > 0:
        body = body[:paren]
    if ":" in body:
        path, name = body.split(":", 1)
        return "//" + path + ":" + name
    return "//" + body + ":" + body.rsplit("/", 1)[-1]


def main():
    root_label = sys.argv[1] if len(sys.argv) > 1 else "//lumen:lde"
    show_edges = "--edges" in sys.argv

    targets = {}
    unresolved = 0
    for path in all_build_files():
        for t in parse_file(path):
            if "$" in t.label or t.label in targets:
                unresolved += 1
                continue
            targets[t.label] = t

    print("parsed %d targets from %d files" % (len(targets), len(list(all_build_files()))))
    if root_label not in targets:
        print("root %s not found" % root_label)
        return 1

    # BFS over deps, recording the parent edge.
    # //ui/ozone/BUILD.gn adds the platform to `deps += ozone_platform_deps`,
    # a list built outside a target, so the Ozone platforms are roots here.
    roots = [root_label] + [r for r in EXTRA_ROOTS if r in targets]
    parent = {r: None for r in roots}
    q = deque(roots)
    missing = {}
    while q:
        cur = q.popleft()
        t = targets.get(cur)
        if not t:
            continue
        for label, kind, cond in t.deps:
            nxt = resolve(label, cur.rsplit(":", 1)[0])
            if nxt is None:
                continue
            if "$" in nxt or nxt not in targets:
                missing.setdefault(nxt, []).append((cur, kind))
                continue
            if nxt not in parent:
                parent[nxt] = (cur, kind)
                q.append(nxt)

    print("closure: %d targets" % len(parent))
    print("unresolved labels: %d" % len(missing))

    def path_to(label):
        steps = []
        cur = label
        while parent.get(cur):
            prev, kind = parent[cur]
            steps.append("%s -[%s]-> %s" % (prev, kind, cur))
            cur = prev
        steps.reverse()
        return steps

    bad = []
    all_bad = []
    for label in targets:
        t = targets[label]
        if t.testonly:
            continue
        for label2, kind, cond in t.deps:
            nxt = resolve(label2, label.rsplit(":", 1)[0])
            nt = targets.get(nxt)
            if nt is not None and nt.testonly:
                entry = (label, kind, nxt, cond, t, nt)
                all_bad.append(entry)
                if label in parent:
                    bad.append(entry)

    testonly = [t for t in targets.values() if t.testonly]
    print("test-only targets in the tree: %d" % len(testonly))
    print("production -> test-only edges in the tree: %d" % len(all_bad))
    print("")
    if not bad:
        print("no production -> test-only edge found in the closure")
    for label, kind, nxt, cond, t, nt in bad:
        print("EDGE %s -[%s]-> %s" % (label, kind, nxt))
        print("  from %s:%d" % (os.path.relpath(t.path, ROOT), t.line))
        print("  to   %s:%d" % (os.path.relpath(nt.path, ROOT), nt.line))
        if cond:
            print("  only under: %s" % cond)
        for s in path_to(label):
            print("    " + s)
        print("")

    # A label whose directory has a BUILD.gn but whose name is not declared is
    # a gn error ("Cannot find any target named ..."), not a pruned directory.
    declared_dirs = set(t.label.rsplit(":", 1)[0] for t in targets.values())
    real_missing = []
    for nxt, edges in sorted(missing.items()):
        if "$" in nxt:
            continue
        d = nxt.rsplit(":", 1)[0]
        if d in declared_dirs:
            real_missing.append((nxt, sorted(edges)[0][0]))
    if real_missing:
        print("")
        print(
            "labels in a present directory but not declared here, so generated "
            "by a template or pruned from this checkout: %d" % len(real_missing)
        )
        for nxt, frm in real_missing:
            print("  %s  (from %s)" % (nxt, frm))

    if show_edges:
        for nxt, edges in sorted(missing.items()):
            print("MISSING %s  (from %s)" % (nxt, ", ".join(e[0] for e in edges)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
